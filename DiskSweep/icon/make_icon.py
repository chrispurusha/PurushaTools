# DiskSweep's icon: a disk, with a sweep across it. Run with a Python that has numpy.
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get('SYNTHLIB_DIR', os.path.join(HERE, '../../../SynthLib')) + '/tools')
from iconDraw import *

tile()
paint(circle(.5, .5, .32), (.62, .66, .72))
for r in (.27, .22, .17):
    paint(circle(.5, .5, r) & ~circle(.5, .5, r - .006), (.45, .49, .55))
a = np.arctan2(y - .5, x - .5)
turn = (a + 2.4) / 1.5
sweep = circle(.5, .5, .32) & (turn > 0) & (turn < 1)
img[sweep, :3] = img[sweep, :3] * (1 - turn[sweep, None]) + np.array((.20, .78, .62)) * turn[sweep, None]
paint(circle(.5, .5, .09), (.12, .12, .14))
paint(circle(.5, .5, .035), (.62, .66, .72))
write(HERE + '/AppIcon-1024.png')
