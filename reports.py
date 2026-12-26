# reports.py <since>: what each crash report written after since says ended the program, and where it stood
import glob, json, os, sys
since = float(sys.argv[1])
paths = [p for d in (os.path.expanduser("~/Library/Logs/DiagnosticReports"), "/Library/Logs/DiagnosticReports", "/Users/runner/Library/Logs/DiagnosticReports")
         for p in glob.glob(d + "/**/*.ips", recursive=True) if os.path.getmtime(p) > since]
for path in sorted(set(paths)):
    print("### report", os.path.basename(path))
    try:
        _, body = open(path, errors="replace").read().split("\n", 1)
        report = json.loads(body)
    except Exception as problem:
        print("unread", repr(problem)); continue
    if not any(word in report.get("procName", "") for word in ("test", "host", "fixture", "keeping", "session")): continue
    for key in ("pid", "procName", "parentProc", "parentPid", "captureTime", "procLaunch", "exception", "termination", "asi", "ktriageinfo", "vmregioninfo"):
        if key in report: print(" ", key, json.dumps(report[key])[:1500])
    images = report.get("usedImages", [])
    for thread in report.get("threads", [])[:8]:
        if thread.get("triggered") or len(report.get("threads", [])) == 1:
            for frame in thread.get("frames", [])[:40]:
                image = images[frame["imageIndex"]].get("name", "?") if frame["imageIndex"] < len(images) else "?"
                print("    ", image, frame.get("symbol", "+%d" % frame.get("imageOffset", 0)), frame.get("symbolLocation", ""), frame.get("sourceFile", ""), frame.get("sourceLine", ""))
