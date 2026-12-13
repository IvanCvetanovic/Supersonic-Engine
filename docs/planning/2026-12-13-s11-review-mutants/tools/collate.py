# Writes mutants.tsv (the named defects of the review pass: the first run, then the run on the final tests) and sweep-results.tsv (the statement-deletion sweep: the first pass,
# then the pass on the final tests) from the result folders of run_mutants.py and sweep.py. The tool of 2026-12-12 read a run folder per half; the review pass has two runs of
# one list and two passes of one sweep, so this one is smaller.
#
#   python3 collate.py mutants FIRST_RESULTS.jsonl FINAL_RESULTS.jsonl > mutants.tsv
#   python3 collate.py sweep FIRST_DIR FINAL_DIR > sweep-results.tsv
#
# A later line of a results file for the same id replaces an earlier one (a mutant run again appends). The notes (mutant-notes.tsv, sweep-notes.tsv, beside this folder's
# README) give the reason a mutant that is alive in the final run is not a defect a test could see.
import sys, os, json, glob, re

HERE = os.path.dirname(os.path.abspath(__file__))

def load_notes(path):
    notes = {}
    if os.path.exists(path):
        for line in open(path):
            line = line.rstrip('\n')
            if line and not line.startswith('#') and '\t' in line:
                k, v = line.split('\t', 1)
                notes[k] = v
    return notes

def last_by_id(path):
    out = {}
    for l in open(path):
        r = json.loads(l)
        out[r['id']] = r
    return out

def status_of(r):
    if r is None: return ''
    return r['status'] + ((' ' + ','.join(r['failing'])) if r.get('failing') else '')

def patch_files():
    files = {}
    for p in glob.glob(os.path.join(HERE, '..', 'patches', '*.patch')):
        m = re.match(r'(R\d+)-', os.path.basename(p))
        f = re.search(r'^diff --git a/(\S+)', open(p).read(), re.M)
        if m and f: files[m.group(1)] = f.group(1)
    return files

def mutants(first_path, final_path):
    first, final = last_by_id(first_path), last_by_id(final_path)
    files = patch_files()
    notes = load_notes(os.path.join(HERE, '..', 'mutant-notes.tsv'))
    print('id\tname\tfile\tbreaks\tfirst run\tfinal run\tnote')
    for k in sorted(set(first) | set(final), key=lambda x: int(x[1:])):
        r = final.get(k) or first.get(k)
        print('\t'.join([k, r['name'], files.get(k, ''), r['what'], status_of(first.get(k)), status_of(final.get(k)), notes.get(k, '')]))

def sweep(first_dir, final_dir):
    def load(d):
        out = {}
        for f in glob.glob(os.path.join(d, '*.jsonl')):
            for l in open(f):
                r = json.loads(l)
                out[(r['file'], r['a'], r['b'])] = r
        return out
    first, final = load(first_dir), load(final_dir)
    notes = load_notes(os.path.join(HERE, '..', 'sweep-notes.tsv'))
    print('file\tlines\tstatement\tfirst pass\tfinal pass\tnote')
    for key in sorted(set(first) | set(final), key=lambda k: (k[0], k[1])):
        r = final.get(key) or first.get(key)
        print('\t'.join([key[0], '%d-%d' % (key[1], key[2]), r['text'], status_of(first.get(key)), status_of(final.get(key)), notes.get('%s:%d' % (key[0], key[1]), '')]))

def main():
    if len(sys.argv) == 4 and sys.argv[1] == 'mutants': mutants(sys.argv[2], sys.argv[3])
    elif len(sys.argv) == 4 and sys.argv[1] == 'sweep': sweep(sys.argv[2], sys.argv[3])
    else: sys.exit('usage: collate.py mutants FIRST FINAL | sweep FIRST_DIR FINAL_DIR')
main()
