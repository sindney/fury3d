#!/usr/bin/env python3
"""Launch Fury in an opt-in gfxrecon desktop capture session."""

import argparse
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parent.parent
VERSION = "v0.1.3"


class CaptureError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def platform_key():
    if platform.system() == "Darwin" and platform.machine() in ("arm64", "aarch64"):
        return "macos-arm64"
    if platform.system() == "Windows" and platform.machine().lower() in ("amd64", "x86_64"):
        return "windows-x64"
    return None


def resolve_tools(home=None, cli=None, gui=None):
    key = platform_key()
    if key is None:
        raise CaptureError("unsupported_platform", "desktop capture supports macOS arm64 and Windows x64")
    home = Path(home or os.environ.get("FURY_GFXRECON_HOME") or
                REPO / "examples" / "gfxrecon-gui").expanduser().resolve()
    if not (home / "gfxrecon-cli").exists() and not (home / "gfxrecon-cli.exe").exists():
        vendored = REPO / "engine" / "ThirdParty" / "gfxrecon-gui" / VERSION / key
        if cli is None and home == (REPO / "examples" / "gfxrecon-gui").resolve() and vendored.exists():
            home = vendored.resolve()
    cli_name = "gfxrecon-cli.exe" if key == "windows-x64" else "gfxrecon-cli"
    gui_name = "gfxrecon-gui.exe" if key == "windows-x64" else "gfxrecon-gui.app"
    cli_path = Path(cli or os.environ.get("FURY_GFXRECON_CLI") or home / cli_name).expanduser().resolve()
    gui_path = Path(gui or os.environ.get("FURY_GFXRECON_GUI") or home / gui_name).expanduser().resolve()
    if not cli_path.is_file():
        raise CaptureError("missing_tool", f"gfxrecon-cli not found at {cli_path}; build fury or set --cli/FURY_GFXRECON_CLI")
    if not gui_path.exists():
        raise CaptureError("missing_tool", f"gfxrecon-gui not found at {gui_path}; build fury or set --gui/FURY_GFXRECON_GUI")
    return cli_path, gui_path


def doctor(cli, settings, api):
    command = [str(cli), "--settings-dir", str(settings), "doctor", "desktop"]
    try:
        completed = subprocess.run(command, capture_output=True, text=True, timeout=30, check=False)
    except OSError as exc:
        raise CaptureError("missing_tool", f"cannot execute {cli}: {exc}") from exc
    except subprocess.TimeoutExpired as exc:
        raise CaptureError("doctor_timeout", f"gfxrecon doctor desktop timed out: {command!r}") from exc
    try:
        payload = json.loads(completed.stdout)
    except json.JSONDecodeError as exc:
        raise CaptureError("doctor_failed", f"invalid doctor desktop JSON from {cli}: {completed.stdout.strip()}") from exc
    if completed.returncode != 0 or not payload.get("ok", False):
        error = payload.get("error", {})
        raise CaptureError(error.get("code", "doctor_failed"),
                           error.get("message") or completed.stderr.strip() or f"doctor desktop exited {completed.returncode}")
    apis = payload.get("result", {}).get("apis", {})
    capability = apis.get(api) if isinstance(apis, dict) else next((item for item in apis if item.get("api") == api), None)
    if not capability:
        raise CaptureError("unsupported_api", f"doctor desktop did not report API '{api}'")
    if not capability.get("supported", False):
        raise CaptureError("unsupported_platform", capability.get("reason") or f"{api} desktop capture is unsupported on this host")
    if not capability.get("available", False):
        raise CaptureError("missing_tool", capability.get("reason") or f"{api} desktop capture tools are unavailable")
    return payload


def require_supported_api(api):
    if platform_key() == "macos-arm64" and api == "vulkan":
        raise CaptureError("unsupported_platform", "gfxrecon-gui v0.1.3 does not support Vulkan capture on macOS")


def check(args):
    require_supported_api(args.api)
    cli, gui = resolve_tools(args.home, args.cli, args.gui)
    with tempfile.TemporaryDirectory(prefix="fury-gfxrecon-check-") as settings:
        doctor(cli, Path(settings), args.api)
    return 0


def capture_session(args):
    require_supported_api(args.api)
    cli, gui = resolve_tools(args.home, args.cli, args.gui)
    executable = Path(args.executable).expanduser().resolve()
    if not executable.exists():
        raise CaptureError("missing_application", f"application not found: {executable}")
    session_root = Path(args.session_root).expanduser().resolve()
    session_root.mkdir(parents=True, exist_ok=True)
    container = Path(tempfile.mkdtemp(prefix=f"{executable.stem}-{args.api}-", dir=session_root)).resolve()
    session = container / "session"
    settings = container / "settings"
    settings.mkdir()
    doctor(cli, settings, args.api)

    command = [str(cli), "--settings-dir", str(settings), "capture", "desktop",
               "--api", args.api, "--exe", str(executable), "--cwd", str(Path(args.cwd).resolve()),
               "--frames", str(args.frames), "--timeout", str(args.timeout), "--out", str(session)]
    command.extend("--arg=" + value for value in args.app_args)
    environment = os.environ.copy()
    environment["FURY_GPU_CAPTURE_SESSION"] = str(session)
    environment["FURY_GFXRECON_SETTINGS_DIR"] = str(settings)
    environment["FURY_GFXRECON_CLI"] = str(cli)
    environment["FURY_GFXRECON_GUI"] = str(gui)
    events_path = session / "events.jsonl"
    print(f"gfxrecon session: {session}", flush=True)
    try:
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=None, text=True,
                                   bufsize=1, env=environment)
    except OSError as exc:
        raise CaptureError("launch_failed", f"cannot start gfxrecon controller: {exc}") from exc
    events = None
    try:
        for line in process.stdout:
            if events is None:
                events = events_path.open("w", encoding="utf-8", newline="\n")
            events.write(line)
            events.flush()
            sys.stdout.write(line)
            sys.stdout.flush()
        return process.wait()
    finally:
        if events is not None:
            events.close()


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--api", choices=("opengl", "vulkan"), default="opengl")
    parser.add_argument("--frames", type=int, default=3)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--session-root", default=str(REPO / "test-artifacts" / "gfxrecon"))
    parser.add_argument("--cwd", default=str(REPO / "examples"))
    parser.add_argument("--home")
    parser.add_argument("--cli")
    parser.add_argument("--gui")
    parser.add_argument("--check", action="store_true",
                        help="Validate tools and host support for the API, then exit without starting a session")
    parser.add_argument("executable", help="Fury executable to launch")
    parser.add_argument("app_args", nargs=argparse.REMAINDER, help="arguments after -- are forwarded literally")
    args = parser.parse_args(argv)
    if args.app_args and args.app_args[0] == "--":
        args.app_args = args.app_args[1:]
    if not 1 <= args.frames <= 1000000:
        parser.error("--frames must be in 1..1000000")
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    return args


def main(argv=None):
    try:
        args = parse_args(argv)
        return check(args) if args.check else capture_session(args)
    except CaptureError as exc:
        print(f"gfxrecon_session: {exc.code}: {exc}", file=sys.stderr)
        return 4 if exc.code in ("unsupported_platform", "unsupported_api", "missing_tool") else 1


if __name__ == "__main__":
    sys.exit(main())
