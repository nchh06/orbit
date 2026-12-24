mod config;
mod ffi;

fn main() -> std::process::ExitCode {
    let args = match config::arguments(std::env::args_os().collect()) {
        Ok(args) => args,
        Err(error) => {
            eprintln!("Orbit: {error}");
            return std::process::ExitCode::from(2);
        }
    };
    ffi::run(args)
}
