#!/usr/bin/env python3
"""macOS: every symbol a framework exports, and how many programs and frameworks of this Mac import each.

usage: imports.py NAME > imports.tsv      (NAME: CoreAudio, AudioToolbox ...; exports from dyld_info)
columns: symbol, apps and daemons that import it, frameworks that import it, up to 6 of the importers."""
import collections
import concurrent.futures
import glob
import os
import subprocess
import sys

name = sys.argv[1]
binary = "/System/Library/Frameworks/%s.framework/%s" % (name, name)


def run(*args):
    return subprocess.run(["dyld_info", *args], capture_output=True, text=True, errors="replace").stdout


known = set()
for line in run("-exports", binary).splitlines():
    words = line.split()
    if len(words) >= 2 and words[0].startswith("0x"):
        known.add(words[1])
    elif words and words[0] == "[re-export]":
        known.add(words[1])

tag = "(from %s)" % name


def imports(path):
    found = set()
    for line in run("-imports", path).splitlines():
        if tag in line:
            found.update(word for word in line.split() if word in known)
    return found


def bundle_main(app):
    directory = app + "/Contents/MacOS/"
    main = directory + os.path.basename(app)[:-4]
    if os.path.exists(main):
        return [main]
    return glob.glob(directory + "*")[:1]


programs = []
for pattern in ("/System/Applications/*.app", "/System/Applications/Utilities/*.app", "/Applications/*.app",
                "/System/Library/CoreServices/*.app"):
    for app in glob.glob(pattern):
        programs.extend(bundle_main(app))
for pattern in ("/usr/sbin/*", "/usr/libexec/*", "/usr/bin/*"):
    programs.extend(p for p in glob.glob(pattern) if os.path.isfile(p))
frameworks = []
for directory in ("/System/Library/Frameworks", "/System/Library/PrivateFrameworks"):
    for bundle in glob.glob(directory + "/*.framework"):
        short = os.path.basename(bundle)[:-10]
        if short != name:
            frameworks.append(bundle + "/" + short)

result = {}
for kind, paths in (("programs", programs), ("frameworks", frameworks)):
    counter = collections.Counter()
    who = collections.defaultdict(list)
    users = []
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        for path, found in zip(paths, pool.map(imports, paths)):
            if found:
                users.append(os.path.basename(path))
            counter.update(found)
            for symbol in found:
                who[symbol].append(os.path.basename(path))
    print("# %s scanned %d, importing %s %d: %s" % (kind, len(paths), name, len(users), " ".join(sorted(users))),
          file=sys.stderr)
    result[kind] = (counter, who)

by_program, program_names = result["programs"]
by_framework, framework_names = result["frameworks"]
print("# %s exports %d" % (name, len(known)), file=sys.stderr)
for symbol in sorted(known, key=lambda n: (-by_program[n], -by_framework[n], n)):
    print("%s\t%d\t%d\t%s" % (symbol, by_program[symbol], by_framework[symbol],
                              " ".join((program_names[symbol] + framework_names[symbol])[:6])))
