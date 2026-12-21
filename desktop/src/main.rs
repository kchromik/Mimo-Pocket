#![cfg_attr(target_os = "windows", windows_subsystem = "windows")]
use std::{
    env,
    io::{BufRead, BufReader},
    path::PathBuf,
    process::{Child, Command, Stdio},
};
use tao::{
    dpi::LogicalSize,
    event::{Event, WindowEvent},
    event_loop::{ControlFlow, EventLoop},
    window::WindowBuilder,
};
use wry::WebViewBuilder;

fn root() -> PathBuf {
    let exe = env::current_exe().expect("application location");
    let dir = exe.parent().unwrap();
    for path in [
        dir.join("../Resources"),
        dir.to_path_buf(),
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join(".."),
    ] {
        if path.join("companion/server.py").is_file() {
            return path;
        }
    }
    dir.to_path_buf()
}
fn start() -> Result<(Child, String), String> {
    let root = root();
    let mut cmd = Command::new(if cfg!(windows) { "python" } else { "python3" });
    #[cfg(target_os = "macos")]
    cmd.env(
        "PATH",
        format!(
            "/opt/homebrew/bin:/usr/local/bin:{}",
            env::var("PATH").unwrap_or_default()
        ),
    );
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(0x08000000);
    }
    cmd.arg("-X").arg("utf8").arg("-B")
        .arg(root.join("companion/server.py"))
        .env("MIMO_DESKTOP", "1");
    if let Some(dir) = env::var_os("MIMO_LIBRARY") {
        cmd.arg("--directory").arg(dir);
    } else if let Ok(dir) = std::fs::read_to_string(root.join("library.path")) {
        cmd.arg("--directory").arg(dir.trim());
    } else if !root.join("desktop/Cargo.toml").exists() {
        let home = env::var_os(if cfg!(windows) {
            "LOCALAPPDATA"
        } else {
            "HOME"
        })
        .ok_or("Kein Benutzerordner")?;
        cmd.arg("--directory")
            .arg(PathBuf::from(home).join("Mimo Pocket/library"));
    }
    let mut child = cmd
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .map_err(|_| "Python 3 ist nicht verfügbar.")?;
    let mut line = String::new();
    BufReader::new(child.stdout.take().unwrap())
        .read_line(&mut line)
        .map_err(|e| e.to_string())?;
    if !line.contains("http://localhost:8766/") {
        let _ = child.kill();
        return Err("Studio konnte nicht starten. Prüfe, ob Port 8766 schon belegt ist.".into());
    }
    Ok((child, "http://127.0.0.1:8766/".into()))
}

fn main() -> wry::Result<()> {
    let events = EventLoop::new();
    let window = WindowBuilder::new()
        .with_title("Mimo Pocket")
        .with_inner_size(LogicalSize::new(1170., 810.))
        .with_min_inner_size(LogicalSize::new(750., 530.))
        .build(&events)
        .unwrap();
    let mut server = None;
    let builder = WebViewBuilder::new();
    let builder=match start(){
        Ok((child,url))=>{server=Some(child);builder.with_url(&url)},
        Err(reason)=>builder.with_html(format!("<meta charset=utf-8><body style='margin:10%;font:20px system-ui;background:#efefed'><h1>Mimo Pocket</h1>{reason}</body>")),
    };
    #[cfg(any(target_os = "macos", windows))]
    let view = builder.build(&window)?;
    #[cfg(target_os = "linux")]
    let view = {
        use tao::platform::unix::WindowExtUnix;
        use wry::WebViewBuilderExtUnix;
        builder.build_gtk(window.default_vbox().unwrap())?
    };
    events.run(move |event, _, flow| {
        let _ = (&view, &window);
        *flow = ControlFlow::Wait;
        if let Event::WindowEvent {
            event: WindowEvent::CloseRequested,
            ..
        } = event
        {
            if let Some(mut child) = server.take() {
                drop(child.stdin.take());
                let _ = child.wait();
            }
            *flow = ControlFlow::Exit;
        }
    })
}
