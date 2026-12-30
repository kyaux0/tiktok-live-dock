#pragma once

#include "protocol.h"

#include <QByteArray>
#include <QObject>
#include <QString>

namespace tld {

// Minimal PCM WAV container used by the alert sounds.
struct WavData {
    quint16 formatTag = 0; // 1 = linear PCM
    quint16 channels = 0;
    quint32 sampleRate = 0;
    quint16 bitsPerSample = 0;
    QByteArray pcm;

    bool isValid() const;
    double durationMs() const;
};

// Strict RIFF/WAVE parser: rejects truncated files, unsupported codecs and
// implausibly large payloads. Only 8-bit and 16-bit PCM are supported.
bool parseWav(const QByteArray &bytes, WavData *out, QString *error = nullptr);

// Scales PCM samples in place (volume clamped to 0.0..1.0).
void applyVolumeToPcm(WavData &wav, double volume);

// Plays alert cues. Never blocks the Qt GUI thread: each playback runs on a
// short-lived worker thread with its own waveOut device. At most four cues
// play at once; excess cues during a gift burst are dropped.
class SoundPlayer : public QObject {
    Q_OBJECT
public:
    explicit SoundPlayer(QObject *parent = nullptr);

    void setSoundsDir(const QString &dir) { m_soundsDir = dir; }
    QString soundsDir() const { return m_soundsDir; }

    // Resolves a cue to a WAV file path. Returns an empty string and sets
    // `error` when the cue is misconfigured.
    static QString resolveCuePath(const SoundCue &cue, const QString &soundsDir, QString *error = nullptr);

    // Plays a loaded cue. Returns false (and sets `error`) on failure.
    bool playCue(const SoundCue &cue, QString *error = nullptr);
    bool playFile(const QString &path, double volume, QString *error = nullptr);

private:
    QString m_soundsDir;
};

} // namespace tld
