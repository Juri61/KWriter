"""Run through the production Display branch, with two injected FBInk failures."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary, shared = (Path(value).resolve() for value in sys.argv[1:])
with tempfile.TemporaryDirectory(prefix="kwriter-fbink-fault-") as folder:
    directory = Path(folder)
    document = directory / "native-test.md"
    spelling = directory / "keys"
    spelling.write_text("Ctrl+n\nShift+m\na\nc\nEnter\nn\ni\nh\na\no\nSpace\nCtrl+s\nCtrl+q\n")
    result = subprocess.run([str(binary), "--headless", "--font", "mock.ttf",
                             "--file", str(document), "--library", str(directory),
                             "--replay", str(spelling), "--rime-shared", str(shared),
                             "--rime-user", str(directory / "rime")],
                            capture_output=True, text=True, check=True, env=dict(os.environ, KWRITER_START_BATTERY="84"))
    assert "Editor document loaded; bytes=0" in result.stderr, result.stderr
    assert "FBInk text element battery failed" in result.stderr, result.stderr
    assert "FBInk refresh failed" in result.stderr, result.stderr
    assert (directory / "Mac.md").read_text() == "你好"
print("Production display path survives text and refresh failures on new-document entry")
