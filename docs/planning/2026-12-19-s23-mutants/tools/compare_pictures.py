# The comparison behind the two wiring survivors (w04, w05): a baseline run of the placement host, a second baseline run (to show what noise there is)
# and a mutant's run, each a --screenshot-ui picture at 1600x900. The statistics overlay's corner (rows 0 to 229, columns 1100 on) prints the frame time and
# is ignored; with it ignored two runs of one build are equal, and a mutant is found by what differs in the gizmo's box. Pictures were written by
# mutate_wiring.py into the scratch folder named below. Needs PIL and numpy.
import numpy as np, sys
from PIL import Image
D = '/tmp/claude-0/s/275387555669/scratchpad/hostshots/'
def load(tag, c):
    return np.asarray(Image.open(D + '%s_%s_ui.png' % (tag, c)).convert('RGB')).astype(int)
for config, mutant in [('C_2d_rotate', 'w04-axis-mask-dropped'), ('D_3d_center_volume', 'w05-pivot-inverted')]:
    base, repeat, got = load('base', config), load('base2', config), load(mutant, config)
    ignore = np.zeros(base.shape[:2], bool)
    ignore[:230, 1100:] = True
    noise = (np.abs(base - repeat).sum(axis=2) > 0) & ~ignore
    diff = (np.abs(got - base).sum(axis=2) > 0) & ~ignore
    box = (np.argwhere(diff).min(0).tolist(), np.argwhere(diff).max(0).tolist()) if diff.any() else None
    print(config, mutant, 'baseline repeat differs in', int(noise.sum()), 'pixels; the mutant in', int(diff.sum()), 'pixels, box (row, column)', box)
