//! Local IPC listener.
//!
//! Windows: a per-user named pipe (`\\.\pipe\tiktok-live-dock-v4-<userhash>`)
//! with one pipe instance per connected client. Unix (compile-gated for future
//! platforms): a user-only Unix domain socket. Transport is newline-delimited
//! JSON frames capped at [`MAX_FRAME_BYTES`]; each client must authenticate
//! with the per-launch random token from `engine.token` before receiving any
//! data.

use crate::protocol::{
    encode_frame, parse_client_frame, ClientMessage, ServerMessage, MAX_FRAME_BYTES,
    PROTOCOL_VERSION,
};
use crate::util::constant_time_eq;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;
use std::time::Duration;
use tokio::io::{AsyncRead, AsyncReadExt, AsyncWrite, AsyncWriteExt, BufReader};
use tokio::sync::mpsc;

/// Per-client outbound queue. A client that cannot keep up is disconnected
/// rather than allowed to grow engine memory without bound.
pub const OUTBOUND_QUEUE_CAPACITY: usize = 512;
pub const HANDSHAKE_TIMEOUT: Duration = Duration::from_secs(10);
const MAX_BAD_FRAMES: u32 = 5;

#[derive(Debug)]
pub struct ClientInfo {
    pub client: String,
    pub client_version: String,
    pub obs_version: Option<String>,
}

#[derive(Debug)]
pub enum IpcEvent {
    Connected {
        client_id: u64,
        tx: mpsc::Sender<Vec<u8>>,
        info: ClientInfo,
    },
    Message {
        client_id: u64,
        msg: ClientMessage,
    },
    Disconnected {
        client_id: u64,
    },
}

/// Encode a server message as a newline-terminated frame.
pub fn encode_server_message(message: &ServerMessage) -> Vec<u8> {
    match encode_frame(message) {
        Ok(frame) => frame,
        Err(e) => {
            // Should be impossible for our own bounded messages; degrade to
            // an error frame instead of panicking the actor.
            format!(
                "{{\"type\":\"error\",\"code\":\"encode_failed\",\"message\":{}}}\n",
                serde_json::to_string(&e).unwrap_or_else(|_| "\"encode failed\"".into())
            )
            .into_bytes()
        }
    }
}

fn reject_frame(code: &str, message: &str) -> Vec<u8> {
    encode_server_message(&ServerMessage::Error {
        code: code.to_string(),
        message: message.to_string(),
    })
}

#[cfg(windows)]
pub async fn run_listener(
    endpoint: &str,
    token: Arc<String>,
    sender: mpsc::Sender<IpcEvent>,
    ready: tokio::sync::oneshot::Sender<std::io::Result<()>>,
) -> std::io::Result<()> {
    use tokio::net::windows::named_pipe::ServerOptions;

    let pipe_path = if endpoint.starts_with(r"\\.\pipe\") {
        endpoint.to_string()
    } else {
        format!(r"\\.\pipe\{endpoint}")
    };
    // `first_pipe_instance` fails if another engine already owns this pipe,
    // giving us a second single-instance guard at the transport level.
    let mut server = match ServerOptions::new()
        .first_pipe_instance(true)
        .create(&pipe_path)
    {
        Ok(server) => {
            let _ = ready.send(Ok(()));
            server
        }
        Err(e) => {
            let msg = e.to_string();
            let _ = ready.send(Err(e));
            return Err(std::io::Error::new(std::io::ErrorKind::Other, msg));
        }
    };
    let next_id = Arc::new(AtomicU64::new(1));

    loop {
        server.connect().await?;
        let connected = server;
        // Create the next instance immediately so a second client can connect
        // while the first is still active.
        server = ServerOptions::new().create(&pipe_path)?;

        let token = token.clone();
        let sender = sender.clone();
        let next_id = next_id.clone();
        tokio::spawn(async move {
            handle_connection(connected, token, sender, next_id).await;
        });
    }
}

#[cfg(unix)]
pub async fn run_listener(
    endpoint: &str,
    token: Arc<String>,
    sender: mpsc::Sender<IpcEvent>,
    ready: tokio::sync::oneshot::Sender<std::io::Result<()>>,
) -> std::io::Result<()> {
    use std::os::unix::fs::PermissionsExt;
    use tokio::net::UnixListener;

    // On Unix the endpoint is the socket path inside the user's data dir.
    let _ = std::fs::remove_file(endpoint);
    let listener = match UnixListener::bind(endpoint) {
        Ok(listener) => {
            let _ = std::fs::set_permissions(endpoint, std::fs::Permissions::from_mode(0o600));
            let _ = ready.send(Ok(()));
            listener
        }
        Err(e) => {
            let msg = e.to_string();
            let _ = ready.send(Err(e));
            return Err(std::io::Error::new(std::io::ErrorKind::Other, msg));
        }
    };
    let next_id = Arc::new(AtomicU64::new(1));
    loop {
        let (stream, _) = listener.accept().await?;
        let token = token.clone();
        let sender = sender.clone();
        let next_id = next_id.clone();
        tokio::spawn(async move {
            handle_connection(stream, token, sender, next_id).await;
        });
    }
}

async fn handle_connection<S>(
    stream: S,
    token: Arc<String>,
    sender: mpsc::Sender<IpcEvent>,
    next_id: Arc<AtomicU64>,
) where
    S: AsyncRead + AsyncWrite + Unpin + Send + 'static,
{
    let (read_half, mut write_half) = tokio::io::split(stream);
    let mut reader = BufReader::new(read_half);

    // ---- Handshake -------------------------------------------------------
    let first = tokio::time::timeout(
        HANDSHAKE_TIMEOUT,
        read_frame_limited(&mut reader, MAX_FRAME_BYTES),
    )
    .await;
    let frame = match first {
        Ok(Ok(Some(frame))) => frame,
        Ok(Ok(None)) => return,
        Ok(Err(_)) => {
            let _ = write_half
                .write_all(&reject_frame(
                    "bad_frame",
                    "invalid or oversized handshake frame",
                ))
                .await;
            let _ = write_half.shutdown().await;
            return;
        }
        Err(_) => {
            let _ = write_half
                .write_all(&reject_frame("handshake_timeout", "handshake timed out"))
                .await;
            let _ = write_half.shutdown().await;
            return;
        }
    };

    let hello = match parse_client_frame(&frame) {
        Ok(ClientMessage::Hello {
            protocol,
            token: supplied,
            client,
            client_version,
            obs_version,
        }) => {
            if !constant_time_eq(supplied.as_bytes(), token.as_bytes()) {
                let _ = write_half
                    .write_all(&reject_frame("auth_failed", "invalid authentication token"))
                    .await;
                let _ = write_half.shutdown().await;
                return;
            }
            if protocol != PROTOCOL_VERSION {
                let _ = write_half
                    .write_all(&reject_frame(
                        "protocol_mismatch",
                        &format!(
                            "engine speaks IPC protocol {PROTOCOL_VERSION}, client requested {protocol}"
                        ),
                    ))
                    .await;
                let _ = write_half.shutdown().await;
                return;
            }
            ClientInfo {
                client: client.chars().take(40).collect(),
                client_version: client_version.chars().take(40).collect(),
                obs_version: obs_version.map(|v| v.chars().take(40).collect()),
            }
        }
        Ok(_) => {
            let _ = write_half
                .write_all(&reject_frame("bad_handshake", "first frame must be hello"))
                .await;
            let _ = write_half.shutdown().await;
            return;
        }
        Err(_) => {
            let _ = write_half
                .write_all(&reject_frame("bad_handshake", "malformed handshake frame"))
                .await;
            let _ = write_half.shutdown().await;
            return;
        }
    };

    let client_id = next_id.fetch_add(1, Ordering::Relaxed);
    let (out_tx, mut out_rx) = mpsc::channel::<Vec<u8>>(OUTBOUND_QUEUE_CAPACITY);

    // Writer task. When the actor drops `out_tx` (or the client is removed),
    // queued frames drain and the pipe is closed.
    let writer = tokio::spawn(async move {
        while let Some(frame) = out_rx.recv().await {
            if write_half.write_all(&frame).await.is_err() {
                break;
            }
            if write_half.flush().await.is_err() {
                break;
            }
        }
        let _ = write_half.shutdown().await;
    });

    if sender
        .send(IpcEvent::Connected {
            client_id,
            tx: out_tx.clone(),
            info: hello,
        })
        .await
        .is_err()
    {
        return;
    }

    // ---- Authenticated request loop --------------------------------------
    let mut bad_frames = 0u32;
    loop {
        match read_frame_limited(&mut reader, MAX_FRAME_BYTES).await {
            Ok(Some(frame)) => match parse_client_frame(&frame) {
                Ok(msg) => {
                    bad_frames = 0;
                    if sender
                        .send(IpcEvent::Message { client_id, msg })
                        .await
                        .is_err()
                    {
                        break;
                    }
                }
                Err(e) => {
                    bad_frames += 1;
                    let _ = out_tx.try_send(reject_frame("bad_frame", &e));
                    if bad_frames >= MAX_BAD_FRAMES {
                        break;
                    }
                }
            },
            Ok(None) => break,
            Err(_) => break,
        }
    }

    let _ = sender.send(IpcEvent::Disconnected { client_id }).await;
    drop(out_tx);
    let _ = writer.await;
}

/// Read one newline-terminated frame with a hard cap. Identical semantics to
/// `protocol::read_frame` but reads from `AsyncRead` via a buffered wrapper.
async fn read_frame_limited<R: tokio::io::AsyncBufRead + Unpin>(
    reader: &mut R,
    max: usize,
) -> std::io::Result<Option<Vec<u8>>> {
    use tokio::io::AsyncBufReadExt;
    let mut frame = Vec::with_capacity(512);
    loop {
        let available = reader.fill_buf().await?;
        if available.is_empty() {
            if frame.is_empty() {
                return Ok(None);
            }
            return Ok(Some(frame));
        }
        if let Some(pos) = available.iter().position(|&b| b == b'\n') {
            if frame.len() + pos + 1 > max {
                return Err(std::io::Error::new(
                    std::io::ErrorKind::InvalidData,
                    "frame exceeds maximum size",
                ));
            }
            frame.extend_from_slice(&available[..=pos]);
            reader.consume(pos + 1);
            return Ok(Some(frame));
        }
        let len = available.len();
        if frame.len() + len > max {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "frame exceeds maximum size",
            ));
        }
        frame.extend_from_slice(available);
        reader.consume(len);
    }
}

/// Platform-neutral connect helper used by integration tests and tools.
#[cfg(windows)]
pub async fn connect_client(
    endpoint: &str,
) -> std::io::Result<tokio::net::windows::named_pipe::NamedPipeClient> {
    use tokio::net::windows::named_pipe::ClientOptions;
    let pipe_path = if endpoint.starts_with(r"\\.\pipe\") {
        endpoint.to_string()
    } else {
        format!(r"\\.\pipe\{endpoint}")
    };
    ClientOptions::new().open(pipe_path)
}

#[cfg(unix)]
pub async fn connect_client(endpoint: &str) -> std::io::Result<tokio::net::UnixStream> {
    tokio::net::UnixStream::connect(endpoint).await
}

/// Read a single newline-terminated frame (handshake helper for tests).
pub async fn read_one_frame<R: AsyncRead + Unpin>(
    stream: &mut R,
    max: usize,
) -> std::io::Result<Option<Vec<u8>>> {
    let mut buf = Vec::new();
    let mut byte = [0u8; 1];
    loop {
        let n = stream.read(&mut byte).await?;
        if n == 0 {
            return if buf.is_empty() {
                Ok(None)
            } else {
                Ok(Some(buf))
            };
        }
        buf.push(byte[0]);
        if byte[0] == b'\n' {
            return Ok(Some(buf));
        }
        if buf.len() >= max {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "frame exceeds maximum size",
            ));
        }
    }
}
