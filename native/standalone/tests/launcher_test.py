"""Host-only launcher checks. Never access device processes or system settings."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[1]
source = (root / "launch.sh").read_text()
subprocess.run(["sh", "-n", str(root / "launch.sh")], check=True)
assert "preventScreenSaver" not in source
assert "killall" not in source
assert "lipc-set-prop" not in source
assert "powerd" in source and "goingToScreenSaver,readyToSuspend" in source
assert 'kill -CONT "$pid"' in source and '${2:-}' in source
assert source.index('kill -CONT "$pid"') < source.index('wait "$LISTENER"')
assert "SIGSTOP" not in source or "kill -STOP" in source
assert "--experimental-pause-ui" in source
assert "/mnt/us/KWriterNative/documents" in source
assert "--recover" in source
menu = json.loads((root / "menu.json").read_text())
assert len(menu["items"][0]["items"]) == 4
ET.parse(root / "config.xml")

with tempfile.TemporaryDirectory(prefix="kw-launch-test-") as folder:
    base = Path(folder).resolve()
    shutil.copy(root / "launch.sh", base / "launch.sh")
    app = base / "kwriter-native"
    listing = base / "mock-keyboards"
    listing.write_text("/dev/input/event5\tTest keyboard\n")
    app.write_text("""#!/bin/sh
[ "$#" = 1 ] || exit 90
case "$1" in
  --list-keyboards) cat "$MOCK_KEYBOARDS" ;;
  --check-display)
    printf '%s\n' "$MOCK_DISPLAY"
    [ "$MOCK_DISPLAY" != "outside the test batch" ] ;;
  *) exit 90 ;;
esac
""")
    app.chmod(0o700)
    # Stop before the real device checks, even when run as root on CI.
    fake_id = base / "id"
    fake_id.write_text('#!/bin/sh\nprintf "501\n"\n')
    fake_id.chmod(0o700)
    env = dict(os.environ, PATH=f"{base}:{os.environ['PATH']}", MOCK_KEYBOARDS=str(listing))

    def launch(*args):
        return subprocess.run(["sh", str(base / "launch.sh"), *args], capture_output=True, text=True, env=env)

    probe = launch("--probe")
    assert probe.returncode == 0 and probe.stdout == listing.read_text()
    assert (base / "keyboards.txt").read_text() == probe.stdout
    for model in ("Basic-2016","Basic-2019","KO1","KO2","KO3","KPW4","Scribe-2022","Scribe-2024","Scribe-2025","Scribe-Colorsoft","KPW5", "Basic-2022", "Basic-2024", "KPW6", "outside the test batch"):
        env["MOCK_DISPLAY"] = model
        display = launch("--check-device")
        assert (display.returncode == 0) == (model != "outside the test batch")
        assert display.stdout.splitlines()[-1] == model
        assert (base / "device-check.txt").read_text() == display.stdout
    legacy=base/"kindlepw2"
    legacy.mkdir()
    shutil.copy(app,legacy/app.name)
    mock=source.replace('/lib/ld-linux-armhf.so.3',str(base/'hard')).replace('/lib/ld-linux.so.3',str(base/'soft'))
    (base/'launch.sh').write_text(mock)
    (base/'soft').touch()
    env['MOCK_DISPLAY']='KO2'
    assert f'Runtime: {legacy/app.name}' in launch('--check-device').stdout
    (base/'hard').touch()
    assert f'Runtime: {app}' in launch('--check-device').stdout
    (base/'launch.sh').write_text(source)
    env['MOCK_DISPLAY']='outside the test batch'
    guard = base / "guard-launch.sh"
    guard.write_text(source.replace('[ "$(id -u)" = 0 ] || fail', 'true || fail')
                     .replace('[ -e /dev/fb0 ] && [ -d /dev/input ] || fail', 'true || fail'))
    rejected = subprocess.run(["sh", str(guard), "--experimental-pause-ui"], env=env,
                              capture_output=True, text=True)
    log = (base / "session.log").read_text()
    assert rejected.returncode != 0 and "display check failed before GUI handoff" in log
    assert "Starting editor" not in log
    assert "explicit probe" in launch().stderr

    def check_startup(message):
        assert launch("--scriptlet").returncode != 0
        log = (base / "session.log").read_text()
        assert message in log, log
        return log

    log = check_startup("Kindle root context required")
    assert "Selected keyboard: Test keyboard" in log
    assert not (base / "keyboard.txt").exists()
    assert not (base / "enable-experimental.txt").exists()

    listing.write_text("")
    check_startup("no compatible keyboard found")
    listing.write_text("/dev/input/event5\tTest keyboard\n/dev/input/event7\tOther keyboard\n")
    check_startup("multiple keyboards found")
    (base / "keyboard.txt").write_bytes(b"Other keyboard\r\n")
    assert "Selected keyboard: /dev/input/event7" in check_startup("Kindle root context required")
    (base / "keyboard.txt").write_text("/dev/input/event5")
    assert "Selected keyboard: /dev/input/event5" in check_startup("Kindle root context required")
    subprocess.run(["sh", "-n", str(root / "KWriter Native.sh")], check=True)
    assert "/mnt/us/extensions/kwriter-native/launch.sh --scriptlet" in (root / "KWriter Native.sh").read_text()
    import base64
    header=(root/"KWriter Native.sh").read_text().splitlines()[:6]
    icon=next(line for line in header if line.startswith("# Icon: data:image/png;base64,"))
    assert base64.b64decode(icon.split(",",1)[1],validate=True).startswith(b"\x89PNG\r\n\x1a\n")
    # Exercise delayed Bluetooth registration without entering device code.
    cold_launch = base / "cold-launch.sh"
    cold_launch.write_text(source.replace('[ "$(id -u)" = 0 ]; then','[ "$(id -u)" = 501 ]; then'))
    (base / "keyboard.txt").unlink()
    listing.write_text("")
    episode = base / "sleep"
    episode.write_text('#!/bin/sh\nprintf "/dev/input/event5\tTest keyboard\n" > "$MOCK_KEYBOARDS"\n')
    episode.chmod(0o700)
    cold = subprocess.run(["sh",str(cold_launch),"--scriptlet"], env=env, capture_output=True, text=True)
    trace = (base / "session.log").read_text()
    assert cold.returncode != 0 and "Waiting for keyboard registration" in trace
    assert "Selected keyboard: Test keyboard" in trace and "Kindle root context required" in trace
    assert "lipc-get-prop" not in source
    app.unlink()
    missing = subprocess.run(["sh", str(base / "launch.sh"), "--probe"], capture_output=True, text=True)
    assert missing.returncode != 0 and "missing executable" in missing.stderr
    # Exercise the real cleanup loop with fake /proc identities and a mock signal sink.
    loop = source[source.index('  while read -r pid stamp; do'):source.index('  done < "$OWNED"')+len('  done < "$OWNED"')]
    (base / 'paused').write_text('41 100\n42 200\n43 300\n')
    script = """
OWNED=paused
identity() {
  case "$1" in
    /proc/41) echo "T 100" ;;
    /proc/42) echo "S 201" ;;
    /proc/43) return 1 ;;
  esac
}
mock_signal() { echo "signal $*"; }
""" + loop.replace('kill -CONT', 'mock_signal -CONT')
    trace = subprocess.run(['sh','-c',script],cwd=base,capture_output=True,text=True,check=True).stdout
    assert [line for line in trace.splitlines() if line.startswith('signal ')]==['signal -CONT 41']*2
print("launcher syntax, metadata, safety invariants and mock probe tests passed")
