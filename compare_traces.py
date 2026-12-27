import collections, glob, re, subprocess, sys
program, folder = sys.argv[1:]
runs = {}
for path in sorted(glob.glob(folder + "/*")):
    lines = open(path).read().splitlines()
    runs[path.rsplit("/", 1)[1]] = (lines[0], [line.split() for line in lines[1:]])
load = next(iter(runs.values()))[0]
addresses = sorted({a for _, sites in runs.values() for site in sites for a in site})
open("addresses", "w").write("\n".join(addresses))
names = subprocess.run(["atos", "-o", program, "-l", load, "-f", "addresses"], capture_output=True, text=True).stdout.splitlines()
name = {a: re.sub(r" \(in [^)]*\)", "", n) for a, n in zip(addresses, names)}
def chains(sites):
    result = []
    for site in sites:
        chain = [name[a] for a in site]
        cut = [i for i, n in enumerate(chain) if n.startswith("install_plugins ")]
        result.append(" < ".join(chain[:cut[0]] if cut else chain))
    return result
counted = {run: chains(sites) for run, (_, sites) in runs.items()}
for run, sites in counted.items():
    print(run, len(sites))
clean = counted["clean-2"]
for run, sites in counted.items():
    if run.startswith("attempt") and len(sites) > 4000:
        first, later = collections.Counter(clean), collections.Counter(sites)
        print("== clean-2 against", run)
        for site in sorted((first - later) | (later - first)):
            print(first[site], later[site], site)
        for index, (a, b) in enumerate(zip(clean, sites)):
            if a != b:
                print("first differ at", index + 1, "\n  ", a, "\n  ", b)
                break
