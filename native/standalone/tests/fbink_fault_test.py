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
    document.write_text("甲乙，后续文字"*50)
    spelling.write_text("Up\nUp\nHome\nRight\nn\nWait 80\ni\nWait 80\nEscape\nCtrl+q\n")
    result=subprocess.run([str(binary),"--headless","--font","mock.ttf","--file",str(document),
        "--replay",str(spelling),"--rime-shared",str(shared),"--rime-user",str(directory/"rime")],
        capture_output=True,text=True,check=True)
    regions=[line.split()[-2:] for line in result.stderr.splitlines() if line.startswith("Popup refresh")]
    assert len(regions)>=3, result.stderr
    assert all(int(w)>=900 and int(h)>=132 for w,h in (regions[0],regions[-1])),regions
    assert any(int(w)*int(h)<900*132 for w,h in regions[1:-1]),regions
    assert document.read_text()=="甲乙，后续文字"*50
    settings=directory/"settings"
    for policy,expected in [(0,"Wave 2 wait 2"),(1,"Wave 4 wait 3"),(2,"Wave 1 wait 3")]:
        (directory/"settings.display").write_text(f"{policy} 0 330\n")
        test=subprocess.run([*result.args,"--preferences",str(settings)],capture_output=True,text=True,check=True)
        assert expected in test.stderr,test.stderr
        assert "Wave 2 wait 2" in test.stderr
        if policy==0:assert "wait 3" not in test.stderr
        if policy!=2:assert "Wave 1 wait" not in test.stderr
    (directory/"settings.display").write_text("2 1 330\n")
    spelling.write_text("n\nWait 60\ni\nWait 60\nSpace\nWait 60\nCtrl+q\n")
    dock=subprocess.run([*result.args,"--preferences",str(settings)],capture_output=True,text=True,check=True)
    assert dock.stderr.count("Wave 1 wait 3")>=3,dock.stderr
    spelling.write_text("n\nWait 60\n"+"i\nWait 45\nBackspace\nWait 45\n"*13+"Wait 1900\nEscape\nWait 1900\nCtrl+q\n")
    burst=subprocess.run([*result.args,"--preferences",str(settings)],capture_output=True,text=True,check=True)
    trace=burst.stderr.split("Wave 1 wait 3")
    assert len(trace)>24 and all("Wave 2 wait" not in part for part in trace[1:-1]),burst.stderr
    assert "Wave 2 wait 0" in trace[-1],burst.stderr
print("Production display path survives text and refresh failures on new-document entry")
