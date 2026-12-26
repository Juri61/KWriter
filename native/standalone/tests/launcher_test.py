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
    for model in ("Kindle-Touch","KPW1","Basic-2014","Voyage","KPW2","KPW3","Colorsoft","Colorsoft-2","Basic-2016","Basic-2019","KO1","KO2","KO3","KPW4","Scribe-2022","Scribe-2024","Scribe-2025","Scribe-Colorsoft","KPW5", "Basic-2022", "Basic-2024", "KPW6", "outside the test batch"):
        env["MOCK_DISPLAY"] = model
        display = launch("--check-device")
        assert (display.returncode == 0) == (model != "outside the test batch")
        assert display.stdout.splitlines()[-1] == model
        assert (base / "device-check.txt").read_text() == display.stdout
    legacy=base/"kindlepw2"
    legacy.mkdir()
    shutil.copy(app,legacy/app.name)
    mock=source.replace('/lib/ld-linux-armhf.so.3',str(base/'hard')).replace('/lib/ld-linux.so.3',str(base/'soft'))
    older=base/'kindle5'
    older.mkdir()
    shutil.copy(app,older/app.name)
    mock=mock.replace('/proc/usid',str(base/'usid'))
    (base/'launch.sh').write_text(mock)
    (base/'soft').touch()
    for code in ('0F','10','11','12','24','1B','1C','1D','1F','20','D4','17','13','C6'):
        for start in ('B0','90'):
            (base/'usid').write_text(start+code+'PRIVATE')
            display=launch('--check-device')
            folder=legacy if code in ('D4','17','13','C6') else older
            assert f'Runtime: {folder/app.name}' in display.stdout and 'PRIVATE' not in display.stdout
    (base/'usid').unlink()
    for model in ('Basic-2014','Voyage','KPW2','KPW3','KO2'):
        env['MOCK_DISPLAY']=model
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

    assert launch("--scriptlet").returncode != 0
    assert "Kindle root context required" in (base / "session.log").read_text()
    subprocess.run(["sh", "-n", str(root / "KWriter Native.sh")], check=True)
    assert "/mnt/us/extensions/kwriter-native/launch.sh --scriptlet" in (root / "KWriter Native.sh").read_text()
    import base64
    header=(root/"KWriter Native.sh").read_text().splitlines()[:6]
    icon=next(line for line in header if line.startswith("# Icon: data:image/png;base64,"))
    assert base64.b64decode(icon.split(",",1)[1],validate=True).startswith(b"\x89PNG\r\n\x1a\n")
    # Run a private copy with fake device paths, a signal sink and no power helpers.
    # Keep the actual preflight, pause, child wait and cleanup code under test.
    (base / "input").mkdir()
    (base / "fb0").touch()
    for pid, name, state in [(41, "awesome", "S"), (42, "statusbar", "S"),
                             (43, "pillow", "T"), (44, "pillow", "t")]:
        proc = base / "proc" / str(pid)
        proc.mkdir(parents=True)
        (proc / "comm").write_text(name + "\n")
        (proc / "stat").write_text(f"{pid} ({name}) {state} " + "0 " * 18 + "100\n")

    mock = mock.replace('/proc/', '"$HERE"/proc/').replace('/var/tmp/', '"$HERE"/')
    mock = mock.replace('/mnt/us/KWriterNative', '"$HERE"/user')
    mock = mock.replace('/dev/fb0', '"$HERE"/fb0').replace('-d /dev/input', '-d "$HERE"/input')
    mock = mock.replace('$(id -u)', '0').replace('command -v lipc-wait-event', 'true')
    mock = mock[:mock.index('mkfifo ')] + 'sleep 1\n' + mock[mock.index('kill -0 "$LISTENER"'):]
    mock = mock.replace("kill -", "mock_signal -")
    assert "kill " not in mock and "lipc-wait-event" not in mock
    mock = mock.replace("set -u", """set -u
mock_signal() { echo "$*" >> "$HERE/signals"; }
sleep() {
  echo wait >> "$HERE/actions"
  case "$REGISTRATION" in
    late) printf '/dev/input/event5\\tTest keyboard\\n' > "$MOCK_KEYBOARDS" ;;
    lost) : > "$MOCK_KEYBOARDS" ;;
  esac
}""")
    (base / "launch.sh").write_text(mock)
    env["MOCK_DISPLAY"] = "KO2"
    app.write_text("""#!/bin/sh
cd "$(dirname "$0")" || exit 1
echo "$1" >> actions
case "$1" in
  --list-keyboards) cat mock-keyboards; exit "$LIST_STATUS" ;;
  --check-display) echo "$MOCK_DISPLAY" ;;
  --check-touch) echo "${KWRITER_LEGACY_TOUCH:-0}" > legacy-touch; exit "$TOUCH_STATUS" ;;
  --root)
    printf '%s\\n' "$@" > args
    sed 's/100$/101/' proc/42/stat > changed && mv changed proc/42/stat
    exit "$EDITOR_STATUS" ;;
  *) exit 90 ;;
esac
""")
    one = "/dev/input/event5\tTest keyboard\n"
    many = one + "/dev/input/event7\tOther keyboard\n"

    def session(keys="", selector="", *, touch=0, mode="--scriptlet", registration="",
                editor=0, listing_status=0, refused=False):
        (base / "proc/42/stat").write_text("42 (statusbar) S " + "0 " * 18 + "100\n")
        listing.write_text(keys)
        (base / "keyboard.txt").write_bytes((selector + "\r\n").encode())
        for name in ("actions", "signals", "args"):
            (base / name).write_text("")
        env.update(TOUCH_STATUS=str(touch), REGISTRATION=registration,
                   EDITOR_STATUS=str(editor), LIST_STATUS=str(listing_status))
        result = launch(mode)
        log = (base / "session.log").read_text()
        actions = (base / "actions").read_text().splitlines()
        signals = (base / "signals").read_text().splitlines()
        args = (base / "args").read_text().splitlines()
        if refused:
            assert result.returncode != 0 and "--root" not in actions and not args, log
            assert not any(s.startswith(("-STOP", "-CONT")) for s in signals), signals
        else:
            assert result.returncode == editor and "--root" in actions, log
            assert signals[-3:] == ["-STOP 41", "-STOP 42", "-CONT 41"], signals
            assert len([s for s in signals if s.startswith(("-STOP", "-CONT"))]) == 3
            if selector:
                assert args[args.index("--keyboard")+1] == selector, args
            else:
                assert "--keyboard" not in args
            assert ("--recover" in args) == (mode == "--experimental-recover")
            if touch == 0:
                assert actions.count("wait") == 1, actions  # listener grace only
        assert not (base / "kwriter-native-session").exists()
        return actions

    for model in ("Kindle-Touch","KPW1","Basic-2014","Voyage","KPW2","KPW3","Colorsoft","Colorsoft-2","KPW6"):
        env["MOCK_DISPLAY"]=f"Display: {model} (test), 8 bpp"
        session()
        assert (base/"legacy-touch").read_text().strip()==("1" if model in ("Kindle-Touch","KPW1","Basic-2014","Voyage","KPW2","KPW3") else "0")
    env["MOCK_DISPLAY"]="KO2"
    session("/dev/input/event5\t001\n", "1", touch=2, refused=True)
    (base/'proc/41/comm').unlink()
    session()
    (base/'proc/41/comm').write_text('awesome\n')
    session(many.replace("Other keyboard", "Test keyboard"), "Test keyboard", touch=2, refused=True)
    for mode in ("--scriptlet", "--experimental-pause-ui", "--experimental-recover"):
        session(mode=mode)
        session(mode=mode, registration="late")
        session(one, mode=mode)
        session(many, mode=mode)
        session(one, "Offline keyboard", mode=mode)
        session(many, "Other keyboard", mode=mode, touch=2)
        session(one, "/dev/input/event5", mode=mode, touch=2)
        assert session(mode=mode, touch=2, registration="late").count("wait") == 2
        assert session(mode=mode, touch=2, refused=True).count("wait") == 4
        session(one, "Offline keyboard", mode=mode, touch=2, refused=True)
        session(many, mode=mode, touch=2, refused=True)
        session(one, mode=mode, touch=2, registration="lost", refused=True)
        session(one, mode=mode, touch=139, refused=True)
        session(one, mode=mode, listing_status=139, refused=True)
        # A competing grab between preflight and editor startup must unwind.
        session(one, mode=mode, touch=2, editor=3)
    settings = base / "user/state/editor-settings.txt"
    settings.write_text("preserved")
    actions = (base / "actions")
    actions.write_text("")
    assert launch("--probe").returncode == 0
    assert launch("--check-device").returncode == 0
    assert actions.read_text().splitlines() == ["--list-keyboards", "--check-display"]
    assert settings.read_text() == "preserved"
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
