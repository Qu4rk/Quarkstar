//! qs-ipa: Rust CLI scaffold for standalone Mach-O analysis.

use std::env;
use std::fs;
use std::path::PathBuf;
use std::process::ExitCode;

use qs_ipa::macho;

fn usage() -> &'static str {
    "usage: qs-ipa analyze <executable> [--out PATH]"
}

fn run(args: &[String]) -> Result<(), String> {
    if args.is_empty() || args[0] == "--help" || args[0] == "-h" {
        println!("{}", usage());
        return Ok(());
    }
    if args[0] != "analyze" {
        return Err(format!("unknown command '{}'; {}", args[0], usage()));
    }
    let mut executable: Option<PathBuf> = None;
    let mut out: Option<PathBuf> = None;
    let mut index = 1usize;
    while index < args.len() {
        match args[index].as_str() {
            "--out" => {
                index += 1;
                if index >= args.len() {
                    return Err("--out requires a path".to_string());
                }
                out = Some(PathBuf::from(&args[index]));
            }
            arg if arg.starts_with("--") => {
                return Err(format!("unknown option '{arg}'; {}", usage()));
            }
            arg => {
                if executable.is_some() {
                    return Err("unexpected extra argument".to_string());
                }
                executable = Some(PathBuf::from(arg));
            }
        }
        index += 1;
    }
    let path = executable.ok_or_else(|| "missing executable path".to_string())?;
    let data = fs::read(&path).map_err(|err| format!("{}: {err}", path.display()))?;
    let analysis = macho::analyze_executable(&data).map_err(|err| {
        format!(
            "error {}: {} ({})",
            err.code,
            err.spec().title,
            err.diagnostics
        )
    })?;
    let mut manifest_written: Option<String> = None;
    if let Some(out_path) = out {
        if let Some(parent) = out_path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent).map_err(|err| format!("{}: {err}", parent.display()))?;
            }
        }
        fs::write(&out_path, macho::manifest_json(&analysis))
            .map_err(|err| format!("{}: {err}", out_path.display()))?;
        manifest_written = Some(out_path.display().to_string());
    }
    println!(
        "{}",
        macho::summary_json(&analysis, manifest_written.as_deref())
    );
    Ok(())
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    match run(&args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(message) => {
            eprintln!("qs-ipa: {message}");
            ExitCode::from(1)
        }
    }
}
