"""Loop-seam check: the wall effects must run on, unaffected by the video looping.

Renders (with UltraWallCli --render-frame) the last frame of lap 1 and the first frame of lap 2 of a looping project,
with the free-running clock and the lap counter set the way real playback sets them (test hooks UW_RENDER_TFREE /
UW_RENDER_ITER), and compares how much the left / right wall change across the loop point with how much they change
between two ordinary frames the same distance apart. A jump (an effect restarting, an entrance animation replaying)
shows as a ratio well above 1.

    python tests/loop_seam.py [path\\to\\UltraWallCli.exe] [project.json]
"""
import os
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
cli = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "release", "bin", "UltraWallCli.exe")
proj = sys.argv[2] if len(sys.argv) > 2 else os.path.join(root, "tests", "projects", "demo_layers.json")
DT = 1.0 / 15            # distance between the compared frames (s)
LOOP = 20.0              # length of the looping timeline (demo_layers: one 20 s clip)

tmp = tempfile.mkdtemp(prefix="uw_seam_")


def render(name, t, tfree=None, lap=None):
    out = os.path.join(tmp, name + ".png")
    env = dict(os.environ, UW_SETTINGS_DIR=os.path.join(tmp, "settings"))
    if tfree is not None:
        env["UW_RENDER_TFREE"] = repr(tfree)
    if lap is not None:
        env["UW_RENDER_ITER"] = str(lap)
    subprocess.run([cli, "--render-frame", proj, "--time", repr(t), "--out", out], env=env, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return np.asarray(Image.open(out).convert("RGB")).astype(np.float32)


def walls(a, b):
    w = a.shape[1]
    return (np.abs(a[:, : w // 4] - b[:, : w // 4]).mean(), np.abs(a[:, 3 * w // 4:] - b[:, 3 * w // 4:]).mean())


ordinary = walls(render("n_a", 9.9), render("n_b", 9.9 + DT))
end_lap1 = render("end1", LOOP - DT / 2)
start_lap2 = render("start2", DT / 2, tfree=LOOP + DT / 2, lap=1)
across = walls(end_lap1, start_lap2)

print("ordinary frame pair : left %.3f  right %.3f" % ordinary)
print("across the loop     : left %.3f  right %.3f" % across)
ratios = [a / max(o, 1e-6) for a, o in zip(across, ordinary)]
print("ratio               : left %.2f  right %.2f   (1.0 = as smooth as ordinary playback)" % tuple(ratios))
if max(ratios) > 1.6:
    print("FAIL: a wall jumps at the loop point")
    sys.exit(1)
print("PASS: wall effects are seamless across the loop")
