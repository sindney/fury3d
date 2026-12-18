#!/usr/bin/env python3
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parent.parent.parent
WRAPPER = REPO / "tools" / "gfxrecon_session.py"
FAKE = r'''#!/usr/bin/env python3
import json, os, sys
with open(os.environ["FAKE_GFXRECON_LOG"], "a", encoding="utf-8") as log:
    log.write(json.dumps({"argv": sys.argv[1:], "session": os.environ.get("FURY_GPU_CAPTURE_SESSION")}) + "\n")
if "doctor" in sys.argv:
    api = sys.argv[-1] if sys.argv[-1] in ("opengl", "vulkan") else "opengl"
    unsupported = os.environ.get("FAKE_UNSUPPORTED") == "1"
    print(json.dumps({"ok": True, "result": {"apis": {
        "opengl": {"supported": not unsupported, "available": True, "reason": "unsupported test"},
        "vulkan": {"supported": False, "available": False, "reason": "unsupported test"}
    }}}))
else:
    session = os.environ["FURY_GPU_CAPTURE_SESSION"]
    os.makedirs(session, exist_ok=True)
    print(json.dumps({"schema": "gfxrecon-desktop-session/1", "event": "armed", "status": "armed", "session": session}))
    print(json.dumps({"schema": "gfxrecon-desktop-session/1", "event": "session_ended", "status": "complete", "session": session}))
'''
# Windows cannot execute a shebang script as gfxrecon-cli.exe, so the same fake is compiled there.
FAKE_CS = r'''using System;
using System.IO;
using System.Text;

static class Fake
{
    static string Json(string value)
    {
        if (value == null) return "null";
        return "\"" + value.Replace("\\", "\\\\").Replace("\"", "\\\"") + "\"";
    }

    static int Main(string[] args)
    {
        string session = Environment.GetEnvironmentVariable("FURY_GPU_CAPTURE_SESSION");
        using (var log = new StreamWriter(Environment.GetEnvironmentVariable("FAKE_GFXRECON_LOG"), true, new UTF8Encoding(false)))
            log.WriteLine("{\"argv\": [" + string.Join(", ", Array.ConvertAll(args, Json)) + "], \"session\": " + Json(session) + "}");

        if (Array.IndexOf(args, "doctor") >= 0)
        {
            bool unsupported = Environment.GetEnvironmentVariable("FAKE_UNSUPPORTED") == "1";
            Console.WriteLine("{\"ok\": true, \"result\": {\"apis\": {\"opengl\": {\"supported\": " + (unsupported ? "false" : "true") +
                ", \"available\": true, \"reason\": \"unsupported test\"}, \"vulkan\": {\"supported\": false, \"available\": false, \"reason\": \"unsupported test\"}}}}");
            return 0;
        }

        Directory.CreateDirectory(session);
        Console.WriteLine("{\"schema\": \"gfxrecon-desktop-session/1\", \"event\": \"armed\", \"status\": \"armed\", \"session\": " + Json(session) + "}");
        Console.WriteLine("{\"schema\": \"gfxrecon-desktop-session/1\", \"event\": \"session_ended\", \"status\": \"complete\", \"session\": " + Json(session) + "}");
        return 0;
    }
}
'''
WINDOWS = sys.platform == "win32"


class GfxreconSessionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.home = self.root / "home"
        self.home.mkdir()
        if WINDOWS:
            self.cli = self.home / "gfxrecon-cli.exe"
            (self.home / "gfxrecon-gui.exe").write_text("fake", encoding="utf-8")
        else:
            self.cli = self.home / "gfxrecon-cli"
            self.cli.write_text(FAKE, encoding="utf-8")
            self.cli.chmod(self.cli.stat().st_mode | stat.S_IXUSR)
            (self.home / "gfxrecon-gui.app").mkdir()
        self.app = self.root / "fury app"
        self.app.write_text("fake", encoding="utf-8")
        self.log = self.root / "calls.jsonl"
        self.env = os.environ.copy()
        self.env["FAKE_GFXRECON_LOG"] = str(self.log)

    def tearDown(self):
        self.temp.cleanup()

    def build_fake_cli(self):
        if not WINDOWS or self.cli.exists():
            return
        csc = Path(os.environ.get("WINDIR", r"C:\Windows")) / "Microsoft.NET" / "Framework64" / "v4.0.30319" / "csc.exe"
        if not csc.is_file():
            self.skipTest("csc.exe is required to build the fake gfxrecon-cli")
        source = self.root / "fake_cli.cs"
        source.write_text(FAKE_CS, encoding="utf-8")
        subprocess.run([str(csc), "/nologo", f"/out:{self.cli}", str(source)], check=True, capture_output=True, text=True)

    def run_wrapper(self, *extra, env=None):
        self.build_fake_cli()
        return subprocess.run([
            sys.executable, str(WRAPPER), "--home", str(self.home), "--session-root", str(self.root / "sessions"),
            *extra, str(self.app), "--", "--rhi=opengl", "literal value with spaces",
        ], capture_output=True, text=True, env=env or self.env, check=False)

    def calls(self):
        return [json.loads(line) for line in self.log.read_text(encoding="utf-8").splitlines()]

    def test_session_protocol_and_literal_arguments(self):
        result = self.run_wrapper("--frames", "4")
        self.assertEqual(result.returncode, 0, result.stderr)
        doctor, capture = self.calls()
        self.assertEqual(doctor["argv"][-2:], ["doctor", "desktop"])
        self.assertIn("--frames", capture["argv"])
        self.assertIn("--arg=literal value with spaces", capture["argv"])
        self.assertFalse(any(arg == "--close-app" for arg in capture["argv"]))
        session = Path(capture["session"])
        self.assertTrue(session.is_absolute())
        self.assertEqual((session / "events.jsonl").read_text(encoding="utf-8"), result.stdout.split("\n", 1)[1])
        second = self.run_wrapper()
        self.assertEqual(second.returncode, 0, second.stderr)
        self.assertNotEqual(capture["session"], self.calls()[-1]["session"])

    def test_check_validates_without_starting_a_session(self):
        result = self.run_wrapper("--check")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertEqual(len(self.calls()), 1)
        self.assertEqual(self.calls()[0]["argv"][-2:], ["doctor", "desktop"])
        self.assertFalse((self.root / "sessions").exists())

        env = self.env.copy()
        env["FAKE_UNSUPPORTED"] = "1"
        result = self.run_wrapper("--check", env=env)
        self.assertEqual(result.returncode, 4)
        self.assertIn("unsupported_platform", result.stderr)

    def test_unsupported_api_is_actionable(self):
        env = self.env.copy()
        env["FAKE_UNSUPPORTED"] = "1"
        result = self.run_wrapper(env=env)
        self.assertEqual(result.returncode, 4)
        self.assertIn("unsupported_platform", result.stderr)

    def test_missing_tool_is_actionable(self):
        result = subprocess.run([
            sys.executable, str(WRAPPER), "--home", str(self.root / "missing"), str(self.app)
        ], capture_output=True, text=True, env=self.env, check=False)
        self.assertEqual(result.returncode, 4)
        self.assertIn("missing_tool", result.stderr)


if __name__ == "__main__":
    unittest.main()
