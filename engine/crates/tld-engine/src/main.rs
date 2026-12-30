use std::process::ExitCode;
use tld_engine::engine::{acquire_instance, parse_args, run};

fn main() -> ExitCode {
    let args = match parse_args(std::env::args().skip(1)) {
        Ok(args) => args,
        Err(e) => {
            eprintln!("tld-engine: {e}");
            return ExitCode::from(2);
        }
    };
    if std::env::var("TLD_BACKGROUND").ok().as_deref() == Some("1") {
        // Engine is a GUI-less background child of OBS. No console is normally
        // attached; nothing to do here, kept as an explicit hook for future use.
    }

    let _guard = match acquire_instance(&args.pipe) {
        Ok(guard) => guard,
        Err(e) if e == "ALREADY_RUNNING" => {
            // Another engine already owns this per-user pipe. Exit quietly so a
            // plugin spawn race does not look like a crash.
            return ExitCode::from(3);
        }
        Err(e) => {
            eprintln!("tld-engine: {e}");
            return ExitCode::from(1);
        }
    };

    let runtime = match tokio::runtime::Builder::new_multi_thread()
        .worker_threads(2)
        .thread_name("tld-engine")
        .enable_all()
        .build()
    {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("tld-engine: could not start async runtime: {e}");
            return ExitCode::from(1);
        }
    };

    match runtime.block_on(run(args)) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("tld-engine: {e}");
            ExitCode::from(1)
        }
    }
}
