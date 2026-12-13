# Writes mutants.tsv (the 286 named defects: the first complete run, then the run on the closing cases) and sweep-results.tsv (the statement-deletion sweep:
# the first pass, then the pass of the survivors on the cases written for them) from the result folders of run_mutants.py and sweep.py.
#
#   python3 collate.py mutants OUT_A OUT_B OUT_C -- OUT_D [OUT_E ...] > mutants.tsv   (A and B the two halves of the first run, C its compile failures redone; D... the survivors again)
#   python3 collate.py sweep   FIRST_DIR... -- RERUN_DIR... > sweep-results.tsv   (the first passes in the order A, B, A-again: a later one replaces an earlier row)
#
import sys, os, json, glob, re

EQUIVALENT = {}   # id -> why a mutant that is alive at the end is not a defect the tests could see (filled from README.md's table by the caller's notes file)

def load_notes(path):
    notes = {}
    if os.path.exists(path):
        for line in open(path):
            line = line.rstrip('\n')
            if line and not line.startswith('#') and '\t' in line:
                k, v = line.split('\t', 1)
                notes[k] = v
    return notes

def mutants(argv):
    split = argv.index('--')
    first_dirs, again_dirs = argv[:split], argv[split + 1:]
    first, again = {}, {}
    for d in first_dirs:
        for l in open(os.path.join(d, 'results.jsonl')):
            r = json.loads(l); first[r['id']] = r   # a later folder (the compile failures, redone) replaces the earlier row
    for d in again_dirs:
        for l in open(os.path.join(d, 'results.jsonl')):
            r = json.loads(l); again[r['id']] = r
    files = {}
    for p in glob.glob(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'patches', '*.patch')):
        m = re.match(r'([A-Z]\d+)-', os.path.basename(p))
        text = open(p).read()
        f = re.search(r'^diff --git a/(\S+)', text, re.M)
        if m and f: files.setdefault(m.group(1), f.group(1))
    notes = load_notes(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'mutant-notes.tsv'))
    print('id\tname\tfile\tbreaks\tfirst run\tfirst run killed by\tclosing run\tclosing run killed by\tnote')
    for k in sorted(first, key=lambda x: (x[0], int(x[1:]))):
        r = first[k]; a = again.get(k)
        final = a['status'] if a else ('SURVIVED (not run again)' if r['status'] == 'SURVIVED' else 'killed in the first run')
        print('\t'.join([k, r['name'], files.get(k, ''), r['what'], r['status'], ','.join(r['failing']), final, ','.join(a['failing']) if a else '', notes.get(k, '')]))

# Statements that survived the first pass for a reason that was understood without a case and were not run a second time (the rest of the survivors were).
NOT_RUN_AGAIN = {
    'src/core/AudioLedger.cpp': [53, 66, 119, 140, 152, 175, 178, 190, 202, 221, 399],
    'src/core/AudioClipInfo.cpp': [51],
    'src/core/AudioMixer.cpp': [38, 181, 192, 308, 422, 514, 582, 618],
    'src/core/AudioClip.cpp': [72, 87, 327, 388],
    'src/core/AudioEngine.cpp': [1014],
    'src/core/AudioSystem.cpp': [100, 115, 116, 118, 125, 158],
    'src/core/FlacDecode.cpp': [143],
}

def sweep(argv):
    split = argv.index('--')
    first_dirs = argv[:split]
    again_dirs = argv[split + 1:]   # the later folder replaces the earlier row of a statement run more than once
    first = {}
    seen = set()   # every line of a first pass: the folders of the second pass hold copies of them (so that only the survivors are run), and a copy is not a result
    for d in first_dirs:   # a later folder replaces the earlier (the compile failures of the WERROR tree, run again in the other)
        for f in glob.glob(os.path.join(d, '*.jsonl')):
            for l in open(f):
                r = json.loads(l); first[(r['file'], r['a'], r['b'])] = r; seen.add(l.strip())
    again = {}
    for d in again_dirs:
        for f in glob.glob(os.path.join(d, '*.jsonl')):
            for l in open(f):
                if l.strip() in seen: continue
                r = json.loads(l); again[(r['file'], r['a'], r['b'])] = r
    notes = load_notes(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'sweep-notes.tsv'))
    print('file\tlines\tstatement\tfirst pass\tkilled by\tsecond pass\tkilled by\tnote')
    for key in sorted(first):
        r = first[key]
        second, by = '', ''
        if r['status'] == 'SURVIVED':
            if key[1] in NOT_RUN_AGAIN.get(key[0], []):
                second = 'not run again'
            elif key in again:
                second, by = again[key]['status'], ','.join(again[key]['failing'])
            else:
                second = 'SURVIVED'   # run again with the same row as the first (the folders hold only rows that differ from it)
        print('\t'.join([key[0], '%d-%d' % (key[1], key[2]), r['text'].replace('\t', ' '), r['status'], ','.join(r['failing']), second, by,
                         notes.get('%s:%d' % (key[0], key[1]), '')]))

if __name__ == '__main__':
    mode = sys.argv[1]
    (mutants if mode == 'mutants' else sweep)(sys.argv[2:])
