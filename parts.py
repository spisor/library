import statistics, sys
names = ["answer before the stop", "stop", "pause", "start", "until it answers", "silence"]
rows = []
for path in sys.argv[1:]:
    events = [line.split() for line in open(path)]
    events = [(float(at), name) for at, name in events]
    try:
        stop = next(at for at, name in events if name == "stop")
        ended = next(at for at, name in events if name == "ended" and at >= stop)
        start = next(at for at, name in events if name == "start" and at >= ended)
        started = next(at for at, name in events if name == "started" and at >= start)
        answers = [at for at, name in events if name == "answer"]
        gap, before, after = max((b - a, a, b) for a, b in zip(answers, answers[1:]))
    except (StopIteration, ValueError):
        print("no swap in", path); continue
    rows.append([stop - before, ended - stop, start - ended, started - start, after - started, gap])
    if gap > 800: print("LONG", path, " ".join("%s %.0f" % pair for pair in zip(names, rows[-1])))
for name, column in zip(names, zip(*rows)):
    column = sorted(column)
    print("%-24s median %6.0f  p90 %6.0f  max %6.0f" % (name, statistics.median(column), column[int(len(column) * .9)], column[-1]))
print("silences:", " ".join("%.0f" % row[-1] for row in rows))
