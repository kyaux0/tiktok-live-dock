#include "sound-player.h"

#include "format.h"

#include <QFile>
#include <QFileInfo>
#include <QtEndian>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#else
#include <QThread>
#endif

namespace tld {

namespace {
constexpr int kMaxWavBytes = 32 * 1024 * 1024;
constexpr int kMaxConcurrentVoices = 4;

quint16 readU16(const QByteArray &b, int off) {
    return qFromLittleEndian<quint16>(reinterpret_cast<const uchar *>(b.constData() + off));
}
quint32 readU32(const QByteArray &b, int off) {
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(b.constData() + off));
}

std::atomic<int> g_activeVoices{0};

#ifdef Q_OS_WIN
void playOnWorkerThread(WavData wav) {
    struct Guard {
        ~Guard() { g_activeVoices.fetch_sub(1); }
    } guard;

    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = wav.channels;
    fmt.nSamplesPerSec = wav.sampleRate;
    fmt.wBitsPerSample = wav.bitsPerSample;
    fmt.nBlockAlign = static_cast<WORD>(wav.channels * (wav.bitsPerSample / 8));
    fmt.nAvgBytesPerSec = wav.sampleRate * fmt.nBlockAlign;
    fmt.cbSize = 0;

    HWAVEOUT device = nullptr;
    if (waveOutOpen(&device, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR || !device) {
        return;
    }

    WAVEHDR header{};
    header.lpData = wav.pcm.data();
    header.dwBufferLength = static_cast<DWORD>(wav.pcm.size());
    if (waveOutPrepareHeader(device, &header, sizeof(header)) != MMSYSERR_NOERROR) {
        waveOutClose(device);
        return;
    }
    if (waveOutWrite(device, &header, sizeof(header)) != MMSYSERR_NOERROR) {
        waveOutUnprepareHeader(device, &header, sizeof(header));
        waveOutClose(device);
        return;
    }

    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(wav.durationMs()) + 3000;
    while ((header.dwFlags & WHDR_DONE) == 0 && GetTickCount64() < deadline) {
        Sleep(4);
    }
    if ((header.dwFlags & WHDR_DONE) == 0) {
        waveOutReset(device);
        Sleep(10);
    }
    waveOutUnprepareHeader(device, &header, sizeof(header));
    waveOutClose(device);
}
#endif

} // namespace

bool WavData::isValid() const {
    return formatTag == 1 && channels >= 1 && channels <= 2 && sampleRate >= 8000 && sampleRate <= 192000 &&
           (bitsPerSample == 8 || bitsPerSample == 16) && pcm.size() > 0 &&
           pcm.size() % (channels * (bitsPerSample / 8)) == 0;
}

double WavData::durationMs() const {
    if (!isValid()) return 0.0;
    const double bytesPerSec = static_cast<double>(sampleRate) * channels * (bitsPerSample / 8);
    return static_cast<double>(pcm.size()) * 1000.0 / bytesPerSec;
}

bool parseWav(const QByteArray &bytes, WavData *out, QString *error) {
    auto fail = [error](const QString &msg) {
        if (error) *error = msg;
        return false;
    };
    if (bytes.size() < 44 || bytes.size() > kMaxWavBytes) return fail(QStringLiteral("WAV file is empty or too large."));
    if (bytes.left(4) != "RIFF" || bytes.mid(8, 4) != "WAVE") return fail(QStringLiteral("Not a RIFF/WAVE file."));

    WavData wav;
    bool haveFmt = false;
    bool haveData = false;
    int pos = 12;
    while (pos + 8 <= bytes.size()) {
        const QByteArray id = bytes.mid(pos, 4);
        const quint32 size = readU32(bytes, pos + 4);
        const int body = pos + 8;
        if (size > static_cast<quint32>(bytes.size() - body)) return fail(QStringLiteral("WAV chunk extends past end of file."));
        if (id == "fmt ") {
            if (size < 16) return fail(QStringLiteral("WAV fmt chunk is too small."));
            wav.formatTag = readU16(bytes, body);
            wav.channels = readU16(bytes, body + 2);
            wav.sampleRate = readU32(bytes, body + 4);
            wav.bitsPerSample = readU16(bytes, body + 14);
            haveFmt = true;
        } else if (id == "data") {
            wav.pcm = bytes.mid(body, static_cast<int>(size));
            haveData = true;
        }
        pos = body + static_cast<int>(size) + static_cast<int>(size & 1u);
    }
    if (!haveFmt || !haveData) return fail(QStringLiteral("WAV file is missing its fmt or data chunk."));
    if (wav.formatTag != 1) return fail(QStringLiteral("Only uncompressed PCM WAV alerts are supported."));
    if (!wav.isValid()) return fail(QStringLiteral("Unsupported WAV format (use 8/16-bit PCM, mono or stereo)."));
    if (out) *out = wav;
    return true;
}

void applyVolumeToPcm(WavData &wav, double volume) {
    if (volume < 0.0) volume = 0.0;
    if (volume > 1.0) volume = 1.0;
    if (!wav.isValid()) return;
    if (volume >= 0.999) return;

    if (wav.bitsPerSample == 16) {
        const int samples = wav.pcm.size() / 2;
        char *data = wav.pcm.data();
        for (int i = 0; i < samples; ++i) {
            const qint16 sample = qFromLittleEndian<qint16>(reinterpret_cast<const uchar *>(data + i * 2));
            const double scaled = std::round(static_cast<double>(sample) * volume);
            const qint16 clamped = static_cast<qint16>(qBound(-32768.0, scaled, 32767.0));
            qToLittleEndian<qint16>(clamped, reinterpret_cast<uchar *>(data + i * 2));
        }
    } else if (wav.bitsPerSample == 8) {
        uchar *data = reinterpret_cast<uchar *>(wav.pcm.data());
        for (int i = 0; i < wav.pcm.size(); ++i) {
            const double shifted = (static_cast<double>(data[i]) - 128.0) * volume;
            const long value = std::lround(128.0 + shifted);
            data[i] = static_cast<uchar>(qBound(0L, value, 255L));
        }
    }
}

SoundPlayer::SoundPlayer(QObject *parent) : QObject(parent) {}

QString SoundPlayer::resolveCuePath(const SoundCue &cue, const QString &soundsDir, QString *error) {
    auto fail = [error](const QString &msg) {
        if (error) *error = msg;
        return QString();
    };
    if (cue.sound == QLatin1String("none")) return fail(QStringLiteral("Sound is set to none."));
    if (cue.sound == QLatin1String("custom")) {
        if (cue.customPath.trimmed().isEmpty()) return fail(QStringLiteral("No custom WAV file was selected."));
        const QFileInfo fi(cue.customPath);
        if (!fi.exists() || !fi.isFile()) return fail(QStringLiteral("Custom sound file not found: %1").arg(cue.customPath));
        return fi.absoluteFilePath();
    }
    const QString file = soundFileName(cue.sound);
    if (file.isEmpty()) return fail(QStringLiteral("Unknown sound cue '%1'.").arg(cue.sound));
    if (soundsDir.isEmpty()) return fail(QStringLiteral("Sounds folder could not be located."));
    const QString path = soundsDir + QLatin1Char('/') + file;
    if (!QFileInfo::exists(path)) return fail(QStringLiteral("Built-in sound file is missing: %1").arg(path));
    return path;
}

bool SoundPlayer::playFile(const QString &path, double volume, QString *error) {
    auto fail = [error](const QString &msg) {
        if (error) *error = msg;
        return false;
    };
    if (g_activeVoices.load() >= kMaxConcurrentVoices) return true; // drop excess cues gracefully
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("Could not open sound file: %1").arg(path));
    const QByteArray bytes = file.read(kMaxWavBytes + 1);
    if (bytes.size() > kMaxWavBytes) return fail(QStringLiteral("Sound file is too large."));
    WavData wav;
    QString parseError;
    if (!parseWav(bytes, &wav, &parseError)) return fail(parseError);
    if (volume <= 0.0) return true;
    applyVolumeToPcm(wav, volume);

#ifdef Q_OS_WIN
    g_activeVoices.fetch_add(1);
    try {
        std::thread(playOnWorkerThread, std::move(wav)).detach();
    } catch (...) {
        g_activeVoices.fetch_sub(1);
        return fail(QStringLiteral("Could not start the sound playback thread."));
    }
#else
    Q_UNUSED(wav);
#endif
    return true;
}

bool SoundPlayer::playCue(const SoundCue &cue, QString *error) {
    if (!cue.enabled) return true;
    const QString path = resolveCuePath(cue, m_soundsDir, error);
    if (path.isEmpty()) return false;
    return playFile(path, cue.volume, error);
}

} // namespace tld
