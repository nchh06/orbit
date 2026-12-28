mod config;
mod display;
mod ffi;

fn main() -> std::process::ExitCode {
    let (args, reload) = match config::arguments(std::env::args_os().collect()) {
        Ok(launch) => launch,
        Err(error) => {
            eprintln!("Orbit: {error}");
            return std::process::ExitCode::from(2);
        }
    };
    ffi::run(args, reload)
}
