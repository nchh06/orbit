mod config;
mod display;
mod ffi;
mod settings;

fn main() -> std::process::ExitCode {
    let args: Vec<_> = std::env::args_os().collect();
    // A broken TOML file must not prevent opening the settings window.
    if args.get(1).is_some_and(|arg| arg == "settings") {
        if args.len() != 2 {
            eprintln!("Usage: orbit settings");
            return std::process::ExitCode::from(2);
        }
        return settings::run();
    }
    let (args, reload) = match config::arguments(args) {
        Ok(launch) => launch,
        Err(error) => {
            eprintln!("Orbit: {error}");
            return std::process::ExitCode::from(2);
        }
    };
    ffi::run(args, reload)
}
