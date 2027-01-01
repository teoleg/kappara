#!/usr/bin/env python3
"""tools/check-screens.py TEXTS [SCREEN...] -- does the dashboard show what kappara said? (docs/APP.md)

With -texts YES the app writes into the file `texts` what kappara answered, file by file, and every
text that is on the screen after that.  This works out from the answers what has to stand there, with
code of its own, and compares.  A text that no check has looked at is a fault too, unless it is one
of the fixed words below: so nothing stays untested without anybody knowing.  A sentence with too little
room ends with "…" in that file, as on the screen, so it is not the text that has to stand there.

Left out is what does not come from kappara: the version, the numbers of the model and of the
phone.  The Scheduler is compared as it stands between two looks, with every thread at its place.
The replay of a snapshot is not in this file: `make check-status` looks at each of its pictures.  Of a
call (Files, Flow) and of a file (Files, Snapshot) all words are compared, and not where they stand.

It prints one line for each screen, and each fault with what was expected.  Every screen has to be in
the file, or only those that are named.  With the other scheduler the screen Scheduler is a screen of
its own here, "Scheduler, EEVDF", and so is the tab of the one that does not run, "Scheduler, not
running".  They are asked for by these names.
"""
import os.path
import re
import sys
from collections import Counter

NAMES = {(0, 0): "Overview", (1, 0): "CPU, Load", (1, 1): "CPU, Threads", (2, 0): "Scheduler",
         (3, 0): "Memory", (3, 1): "Memory, Kernel", (4, 0): "Files, Stack", (4, 1): "Files, Flow",
         (4, 2): "Files, Snapshot", (5, 0): "Streams, Open", (5, 1): "Streams, Modules and drivers", (6, 0): "Network, Traffic",
         (6, 1): "Network, Connections", (7, 0): "Model", (7, 1): "Model, This iPhone"}
MORE_NAMES = {"Scheduler, EEVDF", "Scheduler, not running"}
KEYS = ["Overview", "CPU", "Scheduler", "Memory", "Files", "Streams", "Network", "Model"]
VIEWS = ["Load", "Threads", "Memory", "Kernel", "Stack", "Flow", "Snapshot", "Open", "Modules and drivers",
         "Traffic", "Connections", "Model", "This iPhone"]


# ---- the log ----------------------------------------------------------------

def told(answers):
    """None when kappara left a question open or an answer was cut: then the screen shows what it has."""
    try:
        return Told(answers)
    except (AttributeError, KeyError, TypeError, ValueError):
        return None


def is_eevdf(runq):
    """Which scheduler is it?  With EEVDF each step has three more numbers."""
    return bool(re.search(r"^ +US  STEP .* OWED", runq, re.M))


def looks(log):
    """Each look of the dashboard: (page, view, seconds since the one before, ms that it kept the app
    busy, texts, where the menu begins, what kappara said, what it said before).  The last one is None
    when there was no look before, and the one before it when this look cannot be compared."""
    log = log.replace(b"\r", b"")
    answers, before, at, drawn, record, taken = {}, None, 0, None, None, {}
    layers = None			# the screen Files draws these until the next answer comes
    record_of, snap_of, name = None, None, None	# a record of calls has two answers of its own, one right
						# after the other, and a snapshot of the files has three
    newest = has = None			# what kappara said last of its run queues, and before this look
    head = re.compile(rb"\n(?:answer: (\w+) (\d+)|shown: (\d+) (\d+) ([\d.]+) ([\d.]+) (\d+)"
                      rb"|scheduler: \d+ steps in \S+ s with (.+))\n")
    while True:
        m = head.search(log, at)
        if not m:
            return
        if m[8]:			# the app has a snapshot now: kappara's last answer from dispq
            taken[m[8] == b"EEVDF"] = record
            at = m.end()
            continue
        size = int(m[2] or m[7])
        if m.end() + size > len(log):	# the app still writes
            return
        body = log[m.end():m.end() + size].decode("utf-8", "replace")
        at = m.end() + size
        if m[1]:
            if m[1] == b"cpuload":
                # The screen Scheduler asks for runq after a look, and draws it with that look's ps.
                if "runq" in answers and "ps" in answers:
                    drawn = answers["ps"], answers["runq"]
                layers = answers.get("layers", layers)	# likewise
                answers, has = {}, newest
            before_it, name = name, m[1].decode()
            if (before_it, name) == ("bio", "layers"):
                record_of = answers.pop("bio"), body	# the picture of all layers does not get this one
            elif (before_it, name) == ("extents", "layers"):
                snap_of = answers.pop("buf", ""), answers.pop("extents"), body
            else:
                answers[name] = body
            if m[1] == b"dispq":
                record = body
            elif m[1] in (b"runq", b"eevdf", b"ts"):	# the last two are the switch on Overview
                newest = body
            continue
        texts = [(int(y), int(x), t) for y, x, t in re.findall(r"^(-?\d+) (-?\d+) (.*)$", body, re.M)]
        # The keys at the bottom come last, each as a key and as its name.  They lie over the cards, so
        # they would seem to stand beside what is behind them.
        menu = 0
        while texts and texts[-1][2] in KEYS:
            menu = texts.pop()[0] - 31		# the first key, which goes last: the menu is 62 high
        took, now = float(m[5]), told(answers)
        if not took:			# kappara began again, or the dashboard was just opened
            layers = None
        if now:
            now.layers, now.record_of, now.snap_of = layers, record_of, snap_of
            now.drawn, now.taken = drawn, dict(taken)
            now.turned = bool(drawn) and is_eevdf(has) != is_eevdf(drawn[1])
            # When its drawing is at rest, the Scheduler asks for runq at every look.  Another thread
            # writes the answer down, before these texts or after them.
            follows = head.search(log, at)
            now.rests = "runq" in answers or bool(follows) and follows[1] == b"runq"
        was = before if took else None
        yield int(m[3]), int(m[4]), took, float(m[6]), texts, menu, now if was or not took else None, was
        before = now


# ---- what kappara said ------------------------------------------------------

def threads(ps):
    """The rows of /proc/ps."""
    rows = [dict(tid=int(m[1]), state=m[2], pri=m[3], cls=m[4], time=float(m[5]), name=m[6])
            for m in re.finditer(r"^ +(\d+)  (\w+) +(-|\d+) +(\w+) +([\d.]+)  (.+)$", ps, re.M)]
    for t in rows:
        t["idle"] = t["pri"] == "-"
        t["own"] = t["cls"] == "SYS"
    return rows


class Told:
    """The files of one look, taken apart by the names and places of their columns."""

    def __init__(self, files):
        self.files = {name: "\n".join(l for l in text.split("\n") if not l.startswith("#"))
                      for name, text in files.items()}
        load = self.files["cpuload"]
        self.cores = [dict(busy=float(m[3]), ready=int(m[2]), runs=m[4]) for m in
                      re.finditer(r"^ +(\d+)  \w+ +(\d+) +([\d.]+)  (.+)$", load, re.M)]
        self.switches, self.calls, self.interrupts = (
            float(self.number(load, name)) for name in ("thread switches", "system calls", "interrupts"))
        # Under the number of all interrupts and the heads of the columns: the number of each, who it was, how
        # many came on each core, and the time in microseconds.
        rows = re.search(r"^interrupts: +\d+\n.*\n((?: .*\n)+)", load, re.M)[1].splitlines()
        self.intrs = [dict(irq=r[0], name=r[1], came=[float(v) for v in r[2:-1]], time=float(r[-1]) / 1e6)
                      for r in map(str.split, rows)]
        # Those that have a handler, in the order of /proc/intr: which of them it is, the handler, and the threads
        # that it woke, each with its number, the seconds since then, and its name.
        table, woke = self.files["intr"].strip("\n").split("\n\n")
        woke = [re.fullmatch(r" *(\d+) +(\d+) +([\d.]+) (.+)", line).groups() for line in woke.split("\n")[1:]]
        self.irqs = []
        for irq, *_, handler in map(str.split, table.split("\n")[1:]):
            self.irqs.append(dict(at=[kind["irq"] for kind in self.intrs].index(irq), handler=handler,
                                  woke=[(tid, float(ago), name) for by, tid, ago, name in woke if by == irq]))
        self.kernel = float(self.number(load, "kernel time"))
        self.average = re.search(r"^load average: (\S+) (\S+) (\S+)$", load, re.M).groups()
        self.threads = threads(self.files["ps"])
        self.eevdf = any(t["cls"] == "EEVDF" for t in self.threads)
        mem = self.files["meminfo"]
        self.ram, self.pages, self.free, self.model, self.used, self.unused, self.slab_bytes = (
            int(self.number(mem, n)) for n in ("ram_total_KiB", "pmm_free_pages", "pmm_free_KiB", "model_KiB",
                                               "slab_objs_used", "slab_objs_free", "slab_bytes_tot"))
        self.disks = [dict(dev=m[1], where=m[2], type=m[3], kb=int(m[4]), free=int(m[5])) for m in
                      re.finditer(r"^(\S+)  on  (\S+)  type (\S+)  (\d+) KB, (\d+) KB free$", self.files["mounts"], re.M)]
        blocks = {m[1]: (float(m[2]), float(m[3])) for m in
                  re.finditer(r"^(\S+) +(\d+) +(\d+)$", self.files["mounts"], re.M)}
        for d in self.disks:
            d["read"], d["written"] = blocks.get(d["dev"], (0, 0))
        net = self.files["netif"]
        self.nets = [dict(name=m[1], mtu=int(m[2]), ip=m[3], mask=m[4]) for m in
                     re.finditer(r"^(\w+) +\w+ +(\d+)  (\S+) +(\S+)$", net, re.M)]
        traffic = {m[1]: [float(v) for v in m.groups()[1:]] for m in
                   re.finditer(r"^(\w+) +(\d+) +(\d+) +(\d+) +(\d+)$", net, re.M)}
        for n in self.nets:
            n["pin"], n["in"], n["pout"], n["out"] = traffic[n["name"]]
            if n["ip"] == "0.0.0.0":
                n["ip"] = ""
                n["mask"] = "–"
        self.card = next((n for n in self.nets if not n["name"].startswith("lo") and n["ip"]), None)
        self.router = self.number(net, "gateway")
        self.dns = self.number(net, "dns")
        tcp = self.files["tcp"]
        self.tcp = [dict(state=m[1], port=int(m[2]), peer=m[3], waits=int(m[4]), window=int(m[5]), trip=int(m[6]))
                    for m in re.finditer(r"^(\w+) +(\d+)  (\S+) +sbuf=(\d+) .*?cwnd=(\d+) .*?srtt=(\d+)ms", tcp, re.M)]
        self.segments = [float(v) for v in re.search(r"in=(\d+) out=(\d+) again=(\d+)", tcp).groups()]
        self.drops = {k: float(v) for k, v in re.findall(r"((?:ip|tcp)_\w+)=(\d+)", tcp)}
        self.slabs = [dict(name=m[1], each=int(m[2]), used=int(m[3]), all=int(m[4]), kb=int(m[5])) for m in
                      re.finditer(r"^(\S+) +(\d+) +(\d+) +\d+ +(\d+) +\d+ +(\d+)$", self.files["slabinfo"], re.M)]
        streams = self.files["streams"]
        part = re.split(r"^(registered modules/drivers|drivers by number|disk drivers by number|a read and a write of a program|"
                        r"open streams):$", streams, flags=re.M)
        part = dict(zip(part[1::2], part[2::2]))
        self.modules = part["registered modules/drivers"].split()
        self.drivers = [(int(a), b) for a, b in re.findall(r"(\d+) (\S+)", part["drivers by number"])]
        self.disk_drivers = [(int(a), b) for a, b in re.findall(r"(\d+) (\S+)", part["disk drivers by number"])]
        self.entries = re.findall(r"^  (\S+) +(\S+) +(\S+)$", part["a read and a write of a program"], re.M)
        self.streams = []
        for m in re.finditer(r"^  (\S+) +refs=.*?stack: (\S+(?: -> \S+)*)((?:  \[[^]]*\])*)$", part["open streams"], re.M):
            notes = re.findall(r"\[([^]]*)\]", m[3])
            under = [n[len("linked under "):] for n in notes if n.startswith("linked under ")]
            self.streams.append(dict(name=m[1], stack=m[2].split(" -> "), kernel="kernel" in notes, under="".join(under),
                                     note=", ".join(n for n in notes if n != "kernel" and not n.startswith("linked under "))))
        self.arp = re.findall(r"^(\d[\d.]+) +(\S+) +(\S+) +(\d+)s$", self.files["arp"], re.M)
        self.answers = {k: int(v) for k, v in re.findall(r"^(.+?): +(\d+)$", self.files["tellme"], re.M)}

    @staticmethod
    def number(text, name):
        return re.search(r"^" + re.escape(name) + r": +(\S+)", text, re.M)[1]


def part_of(a, b, took):
    """The part of the time that was worked; never less than nothing, never more than all."""
    return min(max((b - a) / took, 0), 1)


class Second:
    """What happened between two looks."""

    def __init__(self, was, now, took):
        self.cores = [part_of(a["busy"], b["busy"], took) for a, b in zip(was.cores, now.cores)]
        self.busy = sum(self.cores) / len(self.cores)
        old = {t["tid"]: t["time"] for t in was.threads}
        self.threads = {t["tid"]: part_of(old.get(t["tid"], 0), t["time"], took) for t in now.threads}
        self.rate = lambda a, b: max(b - a, 0) / took
        # Of each kind of interrupt: how many came on each core, and the share of one core that they took.
        # That is counted in microseconds, and the rest in hundredths of a second, which can be less.
        self.intrs = [([self.rate(x, y) for x, y in zip(a["came"], b["came"])], part_of(a["time"], b["time"], took))
                      for a, b in zip(was.intrs, now.intrs)]
        self.in_intr = min(sum(share for _, share in self.intrs) / len(now.cores), 1)
        self.busy = max(self.busy, self.in_intr)
        own = sum(self.threads[t["tid"]] for t in now.threads if t["own"] and not t["idle"]) / len(now.cores)
        kernel = max(min(part_of(was.kernel, now.kernel, took * len(now.cores)), self.busy), self.in_intr)
        self.own = min(own, kernel - self.in_intr)	# the kernel's threads
        self.in_calls = kernel - self.in_intr - self.own	# what it did for programs
        self.programs = self.busy - kernel


# ---- the screen -------------------------------------------------------------

UNIT = {"B": 1, "KB": 1024, "MB": 1024 ** 2, "GB": 1024 ** 3}


class Screen:
    def __init__(self, page, view, texts, menu):
        self.name, self.texts, self.seen, self.faults, self.checks = NAMES[page, view], texts, set(), [], 0
        self.menu = menu			# its upper edge: it lies over the cards
        self.moving = False			# the drawing of the Scheduler has not come to rest

    def find(self, text):
        return [i for i, (_, _, t) in enumerate(self.texts) if t == text]

    def fault(self, what):
        self.faults.append(what)

    def take(self, i):
        self.seen.add(i)
        return self.texts[i][2]

    def take_all(self, many):
        """These are the same text more than once, or once.  Returns the first."""
        for i in many:
            self.take(i)
        return many[0]

    def near(self, what, wanted, y):
        """This text stands on that line."""
        self.checks += 1
        at = [i for i in self.find(wanted) if abs(self.texts[i][0] - y) <= 3]
        if at:
            self.take(at[0])
        else:
            self.fault('%s: no "%s" on the line %.0f' % (what, wanted, y))

    def text(self, wanted):
        """This text stands there, as it is."""
        self.checks += 1
        at = [i for i in self.find(wanted) if i not in self.seen] or self.find(wanted)
        if at:
            self.take(at[0])
        else:
            self.fault('nowhere: "%s"' % wanted)

    def beside(self, name, nth=0):
        """What stands to the right of this name, on the same line."""
        at = self.find(name)
        if len(at) <= nth:
            self.fault('no "%s"' % name)
            return []
        y, x, _ = self.texts[at[nth]]
        self.take(at[nth])
        right = [i for i, (y2, x2, _) in enumerate(self.texts) if abs(y2 - y) <= 6 and x2 > x]
        return [self.take(i) for i in sorted(right, key=lambda i: self.texts[i][1])]

    def under(self, name, nth=0):
        """What stands below this name, in the same column."""
        at = self.find(name)
        if len(at) <= nth:
            self.fault('no "%s"' % name)
            return None
        y, x, _ = self.texts[at[nth]]
        self.take(at[nth])
        below = [i for i, (y2, x2, _) in enumerate(self.texts) if y < y2 < y + 45 and abs(x2 - x) <= 3]
        if not below:
            self.fault('nothing under "%s"' % name)
            return None
        return self.take(min(below, key=lambda i: self.texts[i][0]))

    def curve(self, name):
        """What VoiceOver says of a curve: its newest point."""
        at = [i for i, (_, _, t) in enumerate(self.texts) if t.startswith(name + " in the last minute, now ")]
        if not at:
            self.fault('no curve "%s"' % name)
            return ""
        return self.take(at[0]).split(", now ", 1)[1]

    def same(self, what, shown, wanted):
        self.checks += 1
        if shown != wanted:
            self.fault('%s: "%s", expected "%s"' % (what, shown, wanted))

    def value(self, what, shown, wanted, give=0.0):
        """A number with its unit: is it `wanted`, as far as its digits go?  `give`: so much of it
        may be missing, for a rate, because the log has the time with four decimals only."""
        self.checks += 1
        m = re.fullmatch(r"(-?\d+(?:\.(\d+))?) ?(%|B|KB|MB|GB|µs|ms|s|min|h)?", shown or "")
        if not m:
            self.fault('%s: "%s" is not a number, expected %g' % (what, shown, wanted))
            return
        unit = {"%": 0.01, "µs": 1e-6, "ms": 0.001, "s": 1, "min": 60, "h": 3600, None: 1}.get(m[3]) or UNIT[m[3]]
        step = unit / 10 ** len(m[2] or "")
        # The app cuts a number of bytes to whole KB before it rounds.
        cut = 1024 if m[3] in ("KB", "MB", "GB") else 0
        low, high = float(m[1]) * unit - step / 2, float(m[1]) * unit + step / 2 + cut
        slack = give * abs(wanted) + 1e-9 * (1 + abs(wanted))
        if not low - slack <= wanted <= high + slack:
            self.fault('%s: "%s", expected %g' % (what, shown, wanted / unit))

    def share(self, what, shown, wanted, off=0.5):
        """A percentage, rounded.  The log has the time between two looks with four decimals only.  They
        are at least 0.2 seconds apart: hence the 0.03."""
        self.checks += 1
        m = re.fullmatch(r"(\d+)%", shown or "")
        if not m or abs(int(m[1]) - 100 * wanted) > off + 0.03:
            self.fault('%s: "%s", expected %.1f%%' % (what, shown, 100 * wanted))

    def fine(self, what, shown, wanted, off=0.5):
        """A percentage that has a decimal below one percent, when it is not 0%."""
        self.checks += 1
        m = re.fullmatch(r"(\d+)(\.\d)?%", shown or "")
        right = m and abs(float(m[1] + (m[2] or "")) - 100 * wanted) <= (
            0.0501 if m[2] or m[1] == "0" else off + 0.03)
        if not right or (m[2] and wanted > 0.01001) or (not m[2] and m[1] != "0" and wanted < 0.00999):
            self.fault('%s: "%s", expected %.3f%%' % (what, shown, 100 * wanted))

    def of(self, what, shown, used, full, tail=""):
        """"3.4 MB of 512 KB" """
        m = re.fullmatch(r"(\S+ \w+) of (\S+ \w+)" + re.escape(tail), shown or "")
        if not m:
            self.fault('%s: "%s"' % (what, shown))
            return
        self.value(what + ", used", m[1], used)
        self.value(what + ", all", m[2], full)


def kernel_and_idle(now):
    idle = sum(t["idle"] for t in now.threads)
    return sum(t["own"] for t in now.threads) - idle, idle


def disks(now):
    return "%d disk%s" % (len(now.disks), "" if len(now.disks) == 1 else "s")


def space(s, d):
    """How full a disk is, beside its directory."""
    used = d["kb"] - d["free"]
    s.of(d["where"], (s.beside(d["where"]) or [None])[0], 1024 * used, 1024 * d["kb"],
         ", almost full" if used > 0.9 * d["kb"] else "")


# ---- each screen ------------------------------------------------------------
#
# now: what kappara said; sec: what happened since the look before, None when there was none.

def overview(s, now, sec):
    for name in ("Reads, tokens a second", "Writes, tokens a second"):	# from the model, not from kappara
        s.checks += 1
        shown = s.under(name)
        if shown != "–" and not re.fullmatch(r"[\d.]+", shown or ""):
            s.fault('%s: "%s"' % (name, shown))
    load = s.beside("Processor")
    for i, c in enumerate(now.cores):
        at = [k for k, (_, _, t) in enumerate(s.texts) if t.startswith("Core %d" % i)]
        shown = s.take(at[0]) if at else ""
        if sec:
            s.share("core %d" % i, shown.replace("Core %d: " % i, ""), sec.cores[i])
    if sec:
        s.share("processor", load[0] if load else None, sec.busy)
        s.share("curve", s.curve("Load of the processor").replace(" percent", "%"), sec.busy)
    s.of("memory", (s.beside("Memory") or [None])[0], 1024 * (now.ram - now.free), 1024 * now.ram)
    s.same("disks", (s.beside("Files") or [None])[0], disks(now))
    for d in now.disks:
        space(s, d)
    s.same("network", (s.beside("Network") or [None])[0], "Up, " + now.card["ip"] if now.card else "No address yet")
    came, went = s.under("● In now, a second"), s.under("● Out now, a second")
    if sec:
        s.value("in now", came, sum(sec.rate(a["in"], b["in"]) for a, b in sec.nets), 0.001)
        s.value("out now", went, sum(sec.rate(a["out"], b["out"]) for a, b in sec.nets), 0.001)
    s.same("threads", (s.beside("Threads") or [None])[0], str(len(now.threads)))
    s.text("All interfaces together")
    s.text("%d of the kernel, %d idle" % kernel_and_idle(now))
    listens = {t["port"] for t in now.tcp if t["state"] == "LISTEN"}
    there = s.beside("Services")
    s.same("services", there[0] if there else None, str(len(listens)))
    n = sum(t["state"] == "ESTABLISHED" and t["port"] in listens for t in now.tcp)
    s.text("no connection now" if not n else "1 connection now" if n == 1 else "%d connections now" % n)
    s.text("Scheduler: " + ("EEVDF" if now.eevdf else "System V"))


def busy(s, now, sec):
    """The line at the top of both views of the CPU."""
    for i, (_, _, t) in enumerate(s.texts):
        m = re.fullmatch(r"(\d+) cores\.  (\d+%) busy", t)
        if m:
            s.take(i)
            s.same("cores", m[1], str(len(now.cores)))
            s.share("busy", m[2], sec.busy)
            return
    s.fault("no line at the top")


FLASH = "\ufffc "			# a picture in a text is this sign


def numbered(digits, number, name):
    """A number and a name.  Before a short number stands a figure space, as wide as a digit."""
    return number.rjust(digits, "\u2007") + "  " + name


def when(ago):
    """How long ago an interrupt woke a thread."""
    for unit, seconds in (("h", 3600), ("min", 60), ("s", 1)):
        if ago >= seconds:
            return "%d %s ago" % (ago / seconds, unit)
    return "now"


def interrupts(s, now, sec):
    """Each interrupt that has a handler, in the order of /proc/intr: its number and kappara's word for it, how many
    came on each core and the time; below that the handler, and the threads that it woke."""
    total = (s.beside("Interrupts, in the last second") or [None])[0]
    rows = []
    for r in rows_of(s, "IRQ"):
        if s.texts[r[0]][2] == "The kernel, in the last second":
            break
        rows.append([s.take(i) for i in r])
    rows = iter(rows)
    s.same("the heads of the interrupts", s.beside("IRQ"), ["Core 0", "1", "2", "3", "Time"])
    for irq in now.irqs:
        kind = now.intrs[irq["at"]]
        name = kind["name"]
        shown = next(rows, [])
        s.same(name + ", at its place", shown[:1], [numbered(2, kind["irq"], name)])
        s.same(name + ", columns", len(shown), 6)
        if not sec:
            s.same(name, set(shown[1:]), {"–"})
        elif len(shown) == 6:
            came, share = sec.intrs[irq["at"]]
            for core, wanted in enumerate(came):
                s.value("%s on core %d" % (name, core), shown[1 + core], wanted, 0.001)
            if share and shown[5] != "0":
                s.value(name + ", time", shown[5], share, 0.001)
            else:
                s.same(name + ", time", shown[5], "%g" % share)
        s.same(name + ", its handler", next(rows, []), [irq["handler"] + (" woke" if irq["woke"] else "")])
        digits = max([2] + [len(tid) for tid, _, _ in irq["woke"]])
        for tid, ago, who in irq["woke"]:
            s.same("%s woke %s" % (name, who), next(rows, []), [numbered(digits, tid, who), when(ago)])
    s.same("more than the interrupts", list(rows), [])
    if sec:
        s.value("all interrupts", total, sum(sum(came) for came, _ in sec.intrs), 0.001)


def cpu_load(s, now, sec):
    big = s.beside("Processor", len(s.find("Processor")) - 1)
    if sec:
        s.share("processor", big[0] if big else None, sec.busy)
        s.share("curve", s.curve("Load of the processor").replace(" percent", "%"), sec.busy)
        busy(s, now, sec)
        shown = {}
        for i, (_, _, t) in enumerate(s.texts):
            m = re.fullmatch(r"● (Programs|System calls|Kernel threads|Interrupts|Idle) ([\d.]+%)", t)
            if m:
                shown[m[1]] = s.take(i) and m[2]
        # Rounded so that they add up.  So are the interrupts, from one percent on.  Below half a percent they
        # are in the part of the kernel's threads, and between the two they can take one from the others.
        less = sec.in_intr if sec.in_intr < 0.005 else 0
        for name, part in (("Programs", sec.programs), ("System calls", sec.in_calls),
                           ("Kernel threads", sec.own + less), ("Idle", 1 - sec.busy)):
            s.share(name, shown.get(name), part, 1)
        s.fine("Interrupts", shown.get("Interrupts"), sec.in_intr, 1)
        whole = sum(int(v[:-1]) for v in shown.values() if "." not in v)
        s.same("all parts together", whole, 99 if whole == 99 and 0.00499 < sec.in_intr < 0.01001 else 100)
        for name, a, b in (("Thread switches", sec.was.switches, now.switches),
                           ("System calls", sec.was.calls, now.calls),
                           ("Interrupts", sec.was.interrupts, now.interrupts)):
            s.value(name, s.under(name), sec.rate(a, b), 0.001)
    for i, c in enumerate(now.cores):
        shown = s.beside("Core %d" % i)
        if sec:
            s.share("core %d" % i, shown[0] if shown else None, sec.cores[i])
        # Under its curve: who has it now, and how many interrupts came there.
        y, x, _ = s.texts[(s.find("Core %d" % i) or [0])[0]]
        under = [k for k, (y2, x2, t) in enumerate(s.texts) if y < y2 < y + 110 and abs(x2 - x) <= 3 and t.startswith("now: ")]
        s.same("who runs on core %d" % i, s.take(under[0]) if under else None, "now: " + c["runs"])
        if sec and under:
            y = s.texts[under[0]][0]
            right = sorted((x2, k) for k, (y2, x2, _) in enumerate(s.texts) if abs(y2 - y) <= 6 and x2 > x)
            s.value("core %d, interrupts" % i, s.take(right[0][1]).lstrip(FLASH) if right else None,
                    sum(came[i] for came, _ in sec.intrs), 0.001)
    interrupts(s, now, sec)
    s.same("ready", (s.beside("Ready threads, in the run queues") or [None])[0], str(sum(c["ready"] for c in now.cores)))
    s.same("load average", (s.beside("Load average, 1, 5 and 15 min") or [None])[0], "  ".join(now.average))


def rows_of(s, first):
    """The rows of a table below the text `first`: each a list of texts from left to right."""
    at = s.find(first)
    if not at:
        s.fault('no "%s"' % first)
        return []
    top = s.texts[at[0]][0]
    rows = {}
    for i, (y, x, t) in enumerate(s.texts):
        if y > top + 6:
            rows.setdefault(next((k for k in rows if abs(k - y) <= 3), y), []).append((x, i))
    return [[i for _, i in sorted(rows[y])] for y in sorted(rows)]


def cpu_threads(s, now, sec):
    if sec:
        busy(s, now, sec)
    s.same("count", (s.beside("Threads", -1 if len(s.find("Threads")) > 1 else 0) or [None])[0],
           "%d, of these %d of the kernel, %d idle" % ((len(now.threads),) + kernel_and_idle(now)))
    s.same("cores", len(now.cores), 4)			# the next line says so in letters
    s.text("100% is one core here, and all four cores under Load.")
    kinds = [("Programs", [t for t in now.threads if not t["own"]]),
             ("Of the kernel", [t for t in now.threads if t["own"] and not t["idle"]]),
             ("Idle threads", [t for t in now.threads if t["idle"]])]
    listed = []
    for r in rows_of(s, "Priority"):
        if len(r) == 1 and re.match(r"Interrupts, |Programs, |Of the kernel, |Idle threads, ", s.texts[r[0]][2]):
            listed.append((s.take(r[0]), []))
        elif len(r) == 4 and listed:
            listed[-1][1].append([s.take(i) for i in r])
    # The interrupts come first, in kappara's order, with a flash in the place of a number.
    title, rows = listed.pop(0) if listed else ("", [])
    s.same("the first group", title, "Interrupts, before every thread")
    s.same("the interrupts", [r[0] for r in rows], [FLASH[0] + "  " + kind["name"] for kind in now.intrs])
    for i, (r, kind) in enumerate(zip(rows, now.intrs)):
        if sec:
            s.fine(kind["name"] + ", now", r[1], sec.intrs[i][1])
        else:
            s.same(kind["name"] + ", now", r[1], "–")
        s.same(kind["name"] + ", priority", r[2], "–")
        s.value(kind["name"] + ", time", r[3], kind["time"])
    s.same("groups", [name for name, _ in listed], ["%s, %d" % (k, len(v)) for k, v in kinds if v])
    for (title, rows), (_, threads) in zip(listed, [k for k in kinds if k[1]]):
        s.same(title + ": rows", len(rows), len(threads))
        last = 1.0
        for r in rows:
            m = re.fullmatch(r"(\d+)  (.+)", r[0])
            t = next((t for t in threads if m and t["tid"] == int(m[1])), None)
            if not t:
                s.fault('%s: "%s" is not there' % (title, r[0]))
                continue
            s.same("thread %d, name" % t["tid"], m[2], t["name"])
            part = sec.threads[t["tid"]] if sec else 0
            if r[1].endswith("%"):
                s.share("thread %d, now" % t["tid"], r[1], part)
            elif part >= 0.0052:
                s.fault('thread %d, now: "%s", expected %.1f%%' % (t["tid"], r[1], 100 * part))
            else:
                s.same("thread %d, state" % t["tid"], r[1], t["state"].lower())
            s.same("thread %d, priority" % t["tid"], r[2], "–" if t["idle"] else t["pri"])
            s.value("thread %d, time" % t["tid"], r[3], t["time"])
            if not t["idle"] and part > last + 0.0002:
                s.fault("thread %d is not at its place: the busiest first" % t["tid"])
            last = part
        if threads[0]["idle"]:
            s.same("idle threads in the order of the cores", [int(r[0].split()[0]) for r in rows], [t["tid"] for t in threads])


# The drawing of ios/app/runq.c, in its own points.  For each scheduler: what the names of the lanes
# mean, these names, what stands in some of the lanes, and the rule under the drawing.
ROW = 38				# so high is the row of the interrupts, with its lines to the cores
CORE_Y, SLEEP_Y, SMALL = ROW + 76, ROW + 462, 0.72
SYSTEM_V = "priority", ["60", "30", "25", "20", "15", "10", "5", "0"]
EEVDF = "ms to its deadline", ["kernel", "0", "4", "8", "12", "16", "20", "later"]


def core_x(core):
    return 84 + 76 * core


def lane_y(lane):
    return ROW + 190 + 28.4 * lane


def lane_place(lane, nth, of):
    """Where the thread stands that is the nth of so many in this lane; None: it has no place."""
    if of > 10 and nth >= 8:
        return None
    return 79 + nth * (32 if of <= 8 else 236 / (of - 1) if of <= 10 else 28), lane_y(lane)


def seat_place(n):
    return 77.5 + 26.6 * (n % 10), SLEEP_Y + 27 * (n // 10 - 1)


def core_times(dispq):
    """Of a record: how many ms each thread of a program had a core.  Those that had less than half a
    percent of the time are left out.  And how long the record is, as the app says it."""
    part = re.search(r"^record, begun (\d+) ms ago.*\n.*\n((?:.+\n)*)", dispq, re.M)
    steps = [(int(us), *rest) for us, *rest in re.findall(
        r"^ *(\d+)  (run|queue|sleep|end) +(\d+) +\d+ +(-|\d+) +\d+  (\w+)", part[2], re.M)]
    full = len(steps) == 2048
    lasts = steps[-1][0] if full else max(steps[-1][0], 1000 * int(part[1]))
    got, on = Counter(), {}
    for us, step, tid, core, mode in steps + [(lasts, "over", "", "", "")]:
        for c, (who, since) in list(on.items()):
            if step == "over" or who == tid or (step == "run" and c == core):
                got[who] += us - since
                del on[c]
        if step == "run" and mode != "kernel":
            on[core] = tid, us
    digits = 3 if lasts < 9500 else 2 if lasts < 95000 else 1
    return ({tid: us / 1000 for tid, us in got.items() if us >= lasts / 200},
            "%.*f s%s" % (digits, lasts / 1e6, ", full" if full else ""))


def under_the_drawing(s, record):
    """With a snapshot of this scheduler: what each thread got.  Without one: nothing."""
    if not record:
        return
    got, lasts = core_times(record)
    s.text(lasts)
    s.text("Core time")
    at = [i for i, (_, _, t) in enumerate(s.texts) if t.startswith("Core time each thread got, ")]
    shown = re.findall(r", (\d+): (\d+) ms", s.take(at[0])) if at else []
    s.same("the threads with a bar", [tid for tid, _ in shown], sorted(got, key=int))
    for tid, ms in shown:
        s.value("thread %s, core time" % tid, ms, got.get(tid, 0))


def in_box(kind):
    """What stands in the box of an interrupt: its number, when it has a handler, and its name."""
    return kind["name"] if kind["irq"] == "-" else "%(irq)s %(name)s" % kind


def not_running(s, now):
    """The tab of the other scheduler: its lanes, and nobody in them."""
    s.name += ", not running"
    unit, names = SYSTEM_V if now.eevdf else EEVDF
    s.take_all(s.find("Not running"))		# the words, and what VoiceOver says of the drawing
    for wanted in ("System V", "EEVDF", "IRQ", "Ready", unit, "Sleep", *names,
                   *("Core %d" % core for core in range(4)), *map(in_box, now.intrs)):
        s.text(wanted)
    s.same("no interrupts", len(s.find("–")), len(now.intrs))
    for i in s.find("–"):
        s.take(i)


def scheduler(s, now, sec):
    """What kappara said of its run queues after the look before: since then every thread has gone to
    its place.  A look at which one is still on its way is not compared, and s.moving says so."""
    if s.find("Not running"):
        return not_running(s, now)
    # Or the screen was just opened and no thread is drawn yet, or the switch was used: then the lanes
    # are those of the new scheduler already, and the threads still stand where the old one had them.
    ready, core = s.find("Ready"), s.find("Core 0")
    empty = ready and core and not any(re.fullmatch(r"\d+", t) and x > s.texts[ready[0]][1]
                                       and y > s.texts[core[0]][0] for y, x, t in s.texts)
    if not now.rests or now.turned or empty:
        s.moving = True
        return
    if not now.drawn:
        s.fault("kappara was not asked who runs and who waits")
        return
    # The card with the two keys ends 25 points under its last line, and no part of it is under the menu.
    low = max(y for y, _, _ in s.texts)
    s.checks += 1
    if low + 24 > s.menu:
        s.fault("the last line is at %d, and the menu begins at %d: it covers the keys" % (low, s.menu))
    ps, runq = now.drawn
    rows = threads(ps)
    eevdf = is_eevdf(runq)
    s.name += ", EEVDF" if eevdf else ""
    unit, names = EEVDF if eevdf else SYSTEM_V
    steps = re.findall(r"^ +0  (run|queue) +(\d+) +(\d+) +(-|\d+) +\d+  \w+(?: +\S+ +(\S+) +\S+)?$", runq, re.M)
    runs = {int(core): int(tid) for step, tid, _, core, _ in steps if step == "run"}
    waits = [(int(tid), pri, due) for step, tid, pri, _, due in steps if step == "queue"]
    idle = [t["tid"] for t in rows if t["idle"]]
    awake = set(runs.values()) | {tid for tid, _, _ in waits}
    people = sorted({t["tid"] for t in rows if not t["idle"]} | awake)

    for wanted in ("System V", "EEVDF", "IRQ", "Ready", unit, "Sleep"):
        s.text(wanted)
    under_the_drawing(s, now.taken.get(eevdf))
    # From points of the screen to those of the drawing.  The left edge of the text "Core 0" is that of
    # its box, 32 points left of its middle.
    at = [s.find("Core %d" % core) for core in range(4)]
    if not all(at):
        s.fault("the drawing has not four cores")
        return
    (y0, x0, _), (_, x3, _) = s.texts[s.take_all(at[0])], s.texts[s.take_all(at[3])]
    s.take_all(at[1]), s.take_all(at[2])
    scale = (x3 - x0) / (core_x(3) - core_x(0))
    left, top = x0 - scale * (core_x(0) - 32), y0 - scale * (ROW + 51.5)
    # Above the cores: a box for each kind of interrupt, 55 points from one to the next.  In it are the number and the
    # name, and under them how many came in the last second.
    for i, kind in enumerate(now.intrs):
        def box(y):
            return [s.take(k) for k, (y2, x2, _) in enumerate(s.texts)
                    if abs(y2 - top - scale * y) <= 3 and -3 <= x2 - left - scale * (62 + 55 * i) <= 25 * scale]
        s.same("the name of box %d" % i, box(8.5), [in_box(kind)])
        came = box(20.25)
        if sec and len(came) == 1:
            s.value(kind["name"] + " in the last second", came[0], sum(sec.intrs[i][0]), 0.001)
        else:
            s.same(kind["name"] + " in the last second", came, ["–"])
    lanes = sorted((y, i) for i, (y, x, t) in enumerate(s.texts)
                   if abs(x - (left - 14 * scale)) <= 2 and t in names and i not in s.seen)
    s.same("the lanes", [s.take(i) for _, i in lanes], names)

    def lane_of(tid, pri, due):
        """With EEVDF the one whose name is nearest to the time that is left to the thread's deadline;
        "later" is for 24 ms.  Two may be as near: then its number on the screen says which of them it is."""
        if not eevdf or pri != "30":
            return 0 if eevdf else names.index(pri)
        far = [abs(4 * (lane - 1) - float(due)) for lane in range(1, len(names))]
        near = [lane for lane, d in enumerate(far, 1) if d < min(far) + 0.02]
        at = [y for y, _, t in s.texts if t == str(tid)]
        return min(near, key=lambda lane: min((abs(top + scale * lane_y(lane) - y) for y in at), default=0))

    waits = [(lane_of(*w), w[0]) for w in waits]

    want = {}				# where each number has to be: (x, y, how big the ball is)
    for core in range(4):
        tid = runs.get(core)
        ring = tid is None and core < len(idle)
        want[idle[core] if ring else tid] = core_x(core), CORE_Y, 34 / 28 if ring else 1
    of = Counter(lane for lane, _ in waits)
    nth = Counter()
    for lane, tid in waits:
        place = lane_place(lane, nth[lane], of[lane])
        nth[lane] += 1
        if place:
            want[tid] = *place, SMALL
    for lane in of:
        if of[lane] > 10:
            s.near("more in the lane %s" % names[lane], "+%d" % (of[lane] - 8), top + scale * lane_y(lane))
    seats = 30 if len(people) <= 30 else 29
    for n, tid in enumerate(people[:seats]):
        if tid not in awake:
            want[tid] = *seat_place(n), SMALL
    hidden = sum(tid not in awake for tid in people[seats:])
    if hidden:
        s.near("more that sleep", "+%d" % hidden, top + scale * (SLEEP_Y + 27))

    # The number stands in the middle of its ball, 28 points wide.
    shown = {}
    for i, (y, x, t) in enumerate(s.texts):
        if re.fullmatch(r"\d+", t) and x > left + 5 * scale and i not in s.seen:
            shown.setdefault(int(t), []).append((x, y))
            s.take(i)
    for tid, (x, y, big) in want.items():
        x, y = left + scale * (x - 14 * big), top + scale * y
        s.checks += 1
        if not any(abs(x - x2) <= 3 and abs(y - y2) <= 3 for x2, y2 in shown.get(tid, [])):
            s.fault("thread %s is at %s, expected at (%.0f, %.0f)" % (tid, shown.get(tid, "no place"), x, y))
    for tid in shown:
        if tid not in want:
            s.fault("thread %d is there, and nobody told of it" % tid)
    # The name under each core: of the look at which it was drawn, or of this one, which knows more.
    then, since = ({t["tid"]: t["name"] for t in of} for of in (rows, now.threads))
    for core in range(4):
        x, y = left + scale * (core_x(core) - 32), top + scale * (ROW + 38 + 66)
        called = [s.take(i) for i, (y2, x2, t) in enumerate(s.texts)
                  if abs(y2 - y) <= 3 and x - 1 <= x2 <= x + 34 * scale and i not in s.seen]
        tid = runs.get(core)
        right = "idle" if tid is None else then.get(tid)
        if called == [since.get(tid)]:
            right = since[tid]
        s.same("the name on core %d" % core, called, [right] if right else [])


def in_use(s, now):
    """The line at the top of both views."""
    line = [t for _, _, t in s.texts if t.endswith(" in use")]
    s.same("lines at the top", len(line), 1)
    if line:
        s.text(line[0])
        s.of("at the top", line[0], 1024 * (now.ram - now.free), 1024 * now.ram, " in use")


def memory(s, now, sec):
    in_use(s, now)
    shown = s.beside("Memory", len(s.find("Memory")) - 1)
    s.of("memory", shown[0] if shown else None, 1024 * (now.ram - now.free), 1024 * now.ram)
    s.value("curve", s.curve("Memory in use"), 1024 * (now.ram - now.free))
    m = re.fullmatch(r"(\S+ \w+), (\d+) pages", (s.beside("Free") or [""])[0])
    s.value("free", m and m[1], 1024 * now.free)
    s.same("free pages", m and m[2], str(now.pages))
    m = re.fullmatch(r"(\d+), (\S+ \w+)", (s.beside("Kernel objects") or [""])[0])
    s.same("kernel objects", m and m[1], str(now.used))
    s.value("their memory", m and m[2], now.slab_bytes)
    shown = (s.beside("Language model, extra") or [None])[0]
    if now.model:
        s.value("model", shown, 1024 * now.model)
    else:
        s.same("model", shown, "not there")


def memory_kernel(s, now, sec):
    in_use(s, now)
    total = (s.beside("Kernel objects (slab)") or [None])[0]
    s.value("all kinds", total, 1024 * sum(b["kb"] for b in now.slabs))
    rows = [[s.take(i) for i in r] for r in rows_of(s, "In use") if len(r) == 4]
    s.same("kinds", [r[0] for r in rows], [b["name"] for b in now.slabs])
    for r, b in zip(rows, now.slabs):
        s.same(b["name"] + ", each", r[1], "%d B" % b["each"])
        s.same(b["name"] + ", in use", r[2], "%d of %d" % (b["used"], b["all"]))
        s.value(b["name"] + ", memory", r[3], 1024 * b["kb"])


def size(kb):
    """How the app writes the size of a disk."""
    if kb < 1024:
        return "%d KB" % kb
    if kb < 1024 * 1024:
        return ("%.1f MB" if kb < 10240 else "%.0f MB") % (kb / 1024)
    return "%.1f GB" % (kb / 1024 / 1024)


def layers_of(text):
    """What the drawing says for each part of /proc/layers."""
    for m in re.finditer(r"^(\d+) (files?) in (.+)\n((?:.+\n)+)", text, re.M):
        where, rows = m[3].split(), [row.split() for row in m[4].splitlines()]
        yield "%s %s in %s%s: %s" % (m[1], m[2], " ".join(where[:2]), ", …" if len(where) > 2 else "", ", ".join(
            "%s %s" % (name, size(int(one)) if other == "KB" else one) + (", only to read" if other == "-" else "")
            for name, one, other in rows))


def files_stack(s, now, sec):
    """What a read goes through, a card for each disk, in the order of /proc/mounts, and the disk drivers."""
    drawing = [i for i, (_, _, t) in enumerate(s.texts) if re.match(r"\d+ files? in .*: VFS ", t)]
    if now.layers:
        kinds = sorted(layers_of(now.layers))
        s.same("kinds of files", (s.beside("Kinds of files") or [None])[0], str(len(kinds)))
        s.same("the layers", sorted(s.take(drawing[0]).split(".  ")[:-1]) if drawing else None, kinds)
    elif drawing:			# it is from before the answers that count here
        s.beside("Kinds of files")
        s.take(drawing[0])
    s.text(disks(now))
    for i, d in enumerate(now.disks):
        space(s, d)
        s.text("%s, %s" % (d["dev"], d["type"]))
        for what, key in (("Read", "read"), ("Written", "written")):
            shown = s.under(what + " now, a second", i)
            if sec:
                s.value("%s, %s now" % (d["where"], what), shown, 4096 * sec.rate(sec.disks[i][key], d[key]), 0.001)
            m = re.fullmatch(r"(\S+ \w+), (\d+) blocks", (s.beside(what + ", total", i) or [""])[0])
            s.value("%s, %s, total" % (d["where"], what), m and m[1], 4096 * d[key])
            s.same("%s, %s, blocks" % (d["where"], what), m and m[2], "%.0f" % d[key])
    s.same("disk drivers", (s.beside("Disk drivers, by number") or [None])[0], str(len(now.disk_drivers)))
    for number, name in now.disk_drivers:
        s.text("%d  %s" % (number, name))


def calls_of(bio):
    """The calls in /proc/bio: for each the program, its thread, the file, and the steps, which are a sign, a
    function, and what stands behind it."""
    calls = []
    for line in re.sub(r"^#.*\n", "", bio, flags=re.M).splitlines():
        step, call = re.match(r" *(=>|->|<-|<=) (\S+) +(.+)$", line), re.match(r"(.+) (\d+)  (\S.*)$", line)
        if step:
            calls[-1][3].append(step.groups())
        elif call:
            calls.append((*call.groups(), []))
    return calls


def bytes_(n):
    return "%s byte%s" % (n, "" if n == "1" else "s")


def call_drawn(record_of, call, at):
    """What the picture of a read() has to say in this step.  It is one that needs no block, or one block: then each
    function calls the next one, and they return in the other order."""
    bio, layers = record_of
    who, thread, path, steps = call
    down = [(fn, *what.split(None, 1)) for sign, fn, what in steps if ">" in sign]
    back = [what for sign, _, what in steps if "<" in sign][::-1]
    deep = len(down)
    # The kind of this file in /proc/layers has the names of what is not used, and how big the disk is.
    kinds = [(len(place), rows) for where, rows in re.findall(r"^\d+ files? in (.+)\n((?:.+\n)+)", layers + "\n", re.M)
             for place in where.split() if path.startswith(place + "/")]
    way = [row.split() for row in max(kinds)[1].splitlines()]
    disk, kb, _ = way.pop()
    (fd, asked), first, got, system = down[0][2].split(", "), down[1][2].split()[1], back[0], down[1][1]
    boxes = [(who, "thread " + thread)] + [(layer, fn) for fn, layer, _ in down] + [row[:2] for row in way[deep:]]
    handed = [("read(%s, buf, %s)" % (fd, asked), bytes_(got)), (path, bytes_(got))]
    inside = [[], ["%s is a file of %s" % (fd, system)], ["the file ends here"], [], []]
    says = ["File %s of %s is %s. It is a file of %s." % (fd, who, path, system)]
    if deep == 2:
        says += ["The file ends here. There is nothing more to read."]
    else:
        block, held = down[2][2].split()[1], back[2].split()[1]
        handed += [("block " + block, "buffer " + held)]
        inside[2] = ["byte %s is in block %s" % (first, block), "copies %s to buf" % bytes_(got)]
        says += ["%s is at byte %s of the file. That byte is in block %s of the disk." % (who, first, block)]
        if deep == 3:
            inside[3] = ["in memory already"]
            says += ["Block %s is in memory already, in buffer %s. The disk is not needed." % (block, held)]
        else:
            took = back[3].split()[0]
            inside[3] = ["not in memory"]
            handed += [("block %s into buffer %s" % (block, held), took + " µs")]
            says += ["Block %s is in none of the %s buffers. It gets buffer %s." % (
                         block, re.search(r"^record of \S+ ms, (\d+) buffers", bio, re.M)[1], held),
                     "%s reads block %s from %s into buffer %s. That took %s µs." % (
                         down[3][1], block, down[3][2], held, took), "Now block %s is in memory." % block]
        says += ["%s copies %s from buffer %s to buf, in the memory of %s." % (system, bytes_(got), held, who)]
    says += ["%s passes the number on." % down[0][1], "read() gives %s to %s." % (got, who)]
    all_ = says[at - 1]
    for i, (name, fn) in enumerate(boxes):
        if 0 < i <= deep:
            all_ += "  %d down: %s.  %d up: %s." % (i, handed[i - 1][0], 2 * deep + 1 - i, handed[i - 1][1])
        all_ += "  %s, %s%s%s." % (name, fn, ", at work" if i == min(at, 2 * deep - at) else ", not used" if i > deep else "",
                                   "".join(": " + text for text in inside[i]))
    return all_ + "  %s, %s." % (disk, size(int(kb)))


def files_flow(s, now, sec):
    """One read() from top to bottom and back, in the step that one sees, and the list of all calls."""
    s.text(disks(now))
    at = [re.fullmatch(r"(step|call) (\d+) of (\d+)", t) for _, _, t in s.texts]
    at = {m[1]: (int(m[2]), int(m[3])) for m in at if m}
    if not at:				# there is no record yet
        return
    bio, _ = now.record_of
    calls = calls_of(bio)
    (step, steps), (which, many) = at["step"], at["call"]
    who, _, path, way = calls[which - 1]
    s.same("the calls in the record", many, len(calls))
    s.same("the steps of this one", steps, len(way))
    s.text("step %d of %d" % (step, steps))
    s.same("the call", s.beside("%s reads %s" % (who, path)), ["call %d of %d" % (which, many)])
    s.text(call_drawn(now.record_of, calls[which - 1], step))
    s.same("the list", s.beside("Calls", len(s.find("Calls")) - 1),
           ["%d%s" % (many, ", full" if re.search("^full$", bio, re.M) else "")])
    rows = Counter()
    for who, _, _, way in calls:
        row = "%s  %s(%s)" % (who, way[0][1].split("_")[1], way[0][2].split(None, 1)[1].replace(", ", ", buf, "))
        got = way[-1][2]
        s.same(row, s.beside(row, rows[row]), ["%s, %s" % (
            bytes_(got), "disk" if len(way) > 6 else "end" if got == "0" else "memory")])
        rows[row] += 1


def runs(numbers):
    """15, 16, 17 and 20 are "15 to 17, 20"."""
    parts = []
    for n in sorted(numbers):
        if parts and n == parts[-1][1] + 1:
            parts[-1][1] = n
        else:
            parts.append([n, n])
    return ", ".join("%d" % a if a == b else "%d to %d" % (a, b) for a, b in parts)


def squares(many, marks):
    """A box with so many squares: which rows of 16 it has, and where 1, 2 and 3 are.  Of more than 128 squares only the
    rows with one of these are drawn, 8 at most."""
    rows = [r for r in range(0, many, 16) if many <= 128 or any(r <= at < r + 16 for at in marks)][:8]
    words, after = [], 0
    for r in rows:
        words += ["…", str(r)] if r != after else [str(r)]
        after = r + 16
    text = ": rows " + ", ".join(words + ["…"] if after < many else words)
    for mark in 1, 2, 3:
        at = [n for n, of in marks.items() if of == mark and n // 16 * 16 in rows]
        text += "; %d in %s" % (mark, runs(at)) if at else ""
    return text


class Disks:
    """What /proc/buf and /proc/extents say of the blocks: whose they are, and which are in memory."""

    def __init__(self, buf, extents):
        sizes, _, whose, inodes = (part.splitlines()[1:] for part in
                                   re.sub(r"^#.*\n", "", extents, flags=re.M).strip("\n").split("\n\n"))
        self.sizes = {name: int(blocks) for name, blocks, *_ in map(str.split, sizes)}
        buffers = [(name, int(block)) for name, block in
                   re.findall(r"^ *\d+  (\S+) +(\d+) +\d+  \S", buf.split("\nBUF ", 1)[1], re.M)]
        self.buffers, self.held = len(buffers), {at: n for n, at in enumerate(buffers) if at[0] in self.sizes}
        self.files = {path: dict(disk=disk, inode=inode, home=int(home), bytes=size, at=[]) for disk, inode, home, size, path in
                      (row.split(None, 4) for row in inodes)}
        for disk, first, many, _, path in (row.split(None, 4) for row in whose):
            self.files[path]["at"] += range(int(first), int(first) + int(many))

    def in_memory(self, path):
        f = self.files[path]
        return sum((f["disk"], at) in self.held for at in f["at"])


def file_drawn(snap_of, path):
    """What the picture of this file has to say, from top to bottom."""
    buf, extents, layers = snap_of
    all_ = Disks(buf, extents)
    f = all_.files[path]
    disk, at, held, got = f["disk"], f["at"], all_.in_memory(path), bytes_(f["bytes"])
    above, _, name = path.rpartition("/")
    above = all_.files.get(above)
    above = above if above and above["disk"] == disk else None
    vfs, system, buffers, driver, *kb = re.search(
        r"^(\S+) .*\n(\S+) .*\n(\S+) .*\n(\S+) .*\n%s +(\d+) KB$" % disk, layers, re.M).groups()

    def where(blocks):
        pieces = runs(blocks).split(", ")
        return "no block" if not blocks else "block %d" % blocks[0] if len(blocks) == 1 else (
            "%d blocks" % len(blocks) if len(pieces) > 1 else
            "blocks %d and %d" % tuple(blocks) if len(blocks) == 2 else "blocks " + pieces[0])

    def memory(there):
        return "in memory" if there else "not in memory"
    first = ", %d" % at[0] if at else ""
    home = (disk, f["home"])
    parts = ["1 directory, " + ("%s, %s, %s, %s" % (name, f["inode"], where(above["at"]),
                                                    memory(any((disk, n) in all_.held for n in above["at"])))
                                if above else "none, no block"),
             "2 inode %s, %s%s, block %d, %s" % (f["inode"], got, first, f["home"], memory(home in all_.held)),
             "3 data, %s, %s" % (got, where(at)) + (", " + memory(held) if at else "")]
    marks = {n: 3 for n in at}
    marks.update({n: 1 for n in above["at"]} if above else {})
    marks[f["home"]] = 2
    says = ["Directory %s has the name. It says: inode %s." % (path.rpartition("/")[0], f["inode"]) if above else
            "%s shows this directory of %s here." % (vfs, disk)]
    one, them = f["bytes"] == "1", "it" if f["bytes"] == "1" else "them"
    says += ["Inode %s says: %s, %s." % (f["inode"], got, (
        "so it has no block" if not at else
        "and %s in block %d" % ("it is" if one else "they are", at[0]) if len(at) == 1 else
        "from block %d on" % at[0] if ", " not in runs(at) else
        "in %d pieces. The first one begins at block %d" % (runs(at).count(", ") + 1, at[0])))]
    if len(at) == 1:
        says += ["Block %d has %s. %s" % (at[0], them, "A copy is in buffer %d." % all_.held[disk, at[0]] if held else
                                          "It is not in memory.")]
    elif at:
        place = where(at)
        says += ["%s have %s. %s in memory." % (place[0].upper() + place[1:], them, (
            "All of them are" if held == len(at) else "None of them is" if not held else
            "%d of them %s" % (held, "is" if held == 1 else "are")))]
    return "%s, %s.  %s: %s.  %s, %d%s.  %s.  %s, %s%s.  %s" % (
        vfs, path, system, "; ".join(parts), buffers, all_.buffers,
        squares(all_.buffers, {n: marks[b] for (d, b), n in all_.held.items() if d == disk and b in marks}), driver,
        disk, size(int(kb[0])), squares(all_.sizes[disk], marks), "  ".join(says))


def files_snapshot(s, now, sec):
    """One file and its blocks, when that was, and the list of all files on disks."""
    s.text(disks(now))
    drawn = [m for m in (re.fullmatch(r"\S+, (/.*?)\.  \S+: 1 .*", t) for _, _, t in s.texts) if m]
    if not drawn:			# the answers are not here yet
        return
    chosen, all_ = drawn[0][1], Disks(*now.snap_of[:2])
    s.text(file_drawn(now.snap_of, chosen))
    s.same("the file", s.beside(chosen), [bytes_(all_.files[chosen]["bytes"])])
    clock = [s.take(i) for i, (_, _, t) in enumerate(s.texts) if re.fullmatch(r"\d+:\d\d:\d\d(\s[AP]M)?", t)]
    s.same("the times", len(clock), 1)	# it is the phone's, and kappara knows nothing of it
    s.same("the list", s.beside("Files on disks"), [str(len(all_.files))])
    for path in list(all_.files)[:128]:
        many = len(all_.files[path]["at"])
        s.same(path, s.beside(path, int(path == chosen)),
               ["%d of %d in memory" % (all_.in_memory(path), many) if many else "no block"])
    if len(all_.files) > 128:
        s.text("Files that have no room here: %d." % (len(all_.files) - 128))


def kinds_of(now):
    """The open streams, those together that have the same pieces and the same remarks."""
    kinds = {}
    for t in now.streams:
        kinds.setdefault((" ".join(t["stack"]), t["under"], t["kernel"], t["note"]), []).append(t["name"])
    return kinds


def called(stack, names):
    """What a kind of stream is called: what all names begin with, as pipe-a and pipe-b do, or the
    piece under the head when that says too little."""
    if len(set(names)) == 1:
        return names[0]
    shared = os.path.commonprefix(names).rstrip("-_")
    return shared if len(shared) > 2 else (stack.split() * 2)[1]


def streams_line(s, now):
    n = len(kinds_of(now))
    s.text("%d open, of %d kind%s" % (len(now.streams), n, "" if n == 1 else "s"))


def streams_open(s, now, sec):
    streams_line(s, now)
    s.same("open", (s.beside("Open streams") or [None])[0], str(len(now.streams)))
    drawn = [i for i, (_, _, t) in enumerate(s.texts) if re.search(r"\S+, \d+ open(, kernel)?:", t)]
    if len(drawn) != 1:
        s.fault("no drawing")
        return
    drawing = s.take(drawn[0])
    s.same("the functions over the streams", re.match(r"(?:\S+, \S+\.  )*", drawing)[0],
           "".join("%s, %s.  " % (name, reads) for name, reads, _ in now.entries))
    got = Counter((m[1], int(m[2]), bool(m[3]), m[4], m[5] or "") for m in
                  re.finditer(r"(\S+), (\d+) open(, kernel)?: (.*?)(?:, linked under (\S+))?\.  ", drawing))
    want = Counter((called(stack, names), len(names), kernel, stack, under)
                   for (stack, under, kernel, _), names in kinds_of(now).items())
    s.same("the drawing", sorted((got - want).elements()), sorted((want - got).elements()))
    linked = sum(1 for t in now.streams if t["under"])
    about = [i for i, (_, _, t) in enumerate(s.texts) if t.startswith("A read() or write() of a program comes in through")]
    s.same("the text under the drawing", len(about), 1)
    if about:
        says = s.take(about[0])
        first = now.entries[0][0]
        s.same("what stands over the streams", says.startswith(
            "A read() or write() of a program comes in through %s, as it does for a file.  There %s calls the file system, here "
            "the stream head." % (first, first)), True)
        s.same("the kernel's own streams", "  kernel: kappara built these streams for itself" in says,
               any(t["kernel"] for t in now.streams))
        said = re.search(r"  (\S+) is a multiplexor: several streams share it, and (\d+) streams? (?:is|are) linked under it", says)
        if linked:
            s.same("linked under the multiplexor", (said and said[1], said and int(said[2])), ("ip", linked))

    def objects(name):
        those = [b for b in now.slabs if b["name"].startswith(name)]
        return "%d of %d" % (sum(b["used"] for b in those), sum(b["all"] for b in those))
    for name, kind in (("Stream heads in use", "stream_head"), ("Pairs of queues in use", "queue"),
                       ("Messages in use", "mblk"), ("TCP connections in use", "tcp_tcb")):
        s.same(name, (s.beside(name) or [None])[0], objects(kind))


def streams_modules(s, now, sec):
    streams_line(s, now)
    s.same("modules", (s.beside("Modules and drivers, by name") or [None])[0], str(len(now.modules)))
    s.same("drivers", (s.beside("Drivers, by number") or [None])[0], str(len(now.drivers)))
    chips = [i for i, (_, _, t) in enumerate(s.texts) if all(m in re.split(r"\W+", t) for m in now.modules)]
    if chips:
        s.checks += 1
        s.take(chips[0])
    else:
        for m in now.modules:
            s.text(m)
    for number, name in now.drivers:
        s.text("%d  %s" % (number, name))


def network_traffic(s, now, sec):
    s.text("Up.  %s has %s" % (now.card["name"], now.card["ip"]) if now.card else "No address yet")
    for i, n in enumerate(now.nets):
        address = "no address" if not n["ip"] else n["ip"] + (", kappara to itself" if n["name"].startswith("lo") else "")
        s.same(n["name"], (s.beside(n["name"]) or [None])[0], address)
        came, went = s.under("● In now, a second", i), s.under("● Out now, a second", i)
        for what, bytes_, packets in (("In, total", "in", "pin"), ("Out, total", "out", "pout")):
            m = re.fullmatch(r"(\S+ \w+), (\d+) packets", (s.beside(what, i) or [""])[0])
            s.value("%s, %s" % (n["name"], what), m and m[1], n[bytes_])
            s.same("%s, %s, packets" % (n["name"], what), m and m[2], "%.0f" % n[packets])
        s.same(n["name"] + ", mask", (s.beside("Mask", i) or [None])[0], n["mask"])
        s.same(n["name"] + ", biggest packet", (s.beside("Biggest packet", i) or [None])[0], "%d bytes" % n["mtu"])
        shown = (s.beside("Packets now, a second", i) or [""])[0]
        if sec:
            a = next(a for a, b in sec.nets if b is n)
            s.value(n["name"] + ", in now", came, sec.rate(a["in"], n["in"]), 0.001)
            s.value(n["name"] + ", out now", went, sec.rate(a["out"], n["out"]), 0.001)
            s.same(n["name"] + ", curve", s.curve("Traffic of " + n["name"]), "%s in and %s out a second" % (came, went))
            m = re.fullmatch(r"(\d+) in, (\d+) out", shown)
            s.value(n["name"] + ", packets in", m and m[1], sec.rate(a["pin"], n["pin"]), 0.001)
            s.value(n["name"] + ", packets out", m and m[2], sec.rate(a["pout"], n["pout"]), 0.001)
    s.same("router", (s.beside("Router") or [None])[0], now.router)
    s.same("name server", (s.beside("Name server") or [None])[0], now.dns)


def network_connections(s, now, sec):
    s.text("Up.  %s has %s" % (now.card["name"], now.card["ip"]) if now.card else "No address yet")
    listens = [t["port"] for t in now.tcp if t["state"] == "LISTEN"]
    peers = [t for t in now.tcp if t["state"] not in ("LISTEN", "CLOSED", "BOUND")]
    if peers:
        s.text("Window: how much TCP may send at once.")
    more = len(peers) - 64				# so many have room
    if more > 0:
        s.text("And %d more connection%s" % (more, "" if more == 1 else "s"))
        peers = peers[:64]
    for port in listens:
        there = sum(t["state"] == "ESTABLISHED" and t["port"] == port for t in now.tcp)
        s.text("%sport %d, %s" % ({21: "ftpd, ", 23: "telnetd, ", 8080: "modeld, "}.get(port, ""), port,
                                  "%d connected" % there if there else "waits"))
    known = {21: "FTP, copies files", 23: "Telnet, a shell", 8080: "The language model"}
    for port in listens:
        s.text(known.get(port, "FTP, a copy" if 30000 <= port < 30008 else "A program"))
    if not listens:
        s.text("None")
    for t in peers:
        s.text("%s, port %d" % (t["peer"], t["port"]))
        s.text(t["state"].lower().replace("_", " "))
    said = [i for i, (_, _, t) in enumerate(s.texts) if t.startswith("round trip ")]
    s.same("connections", len(said), len(peers))
    for i, t in zip(sorted(said, key=lambda i: s.texts[i][0]), peers):
        m = re.fullmatch(r"round trip (\d+) ms, window (\S+ \w+), (?:nothing waits|(\S+ \w+) wait to be sent)", s.take(i))
        if not m:
            s.fault('"%s"' % s.texts[i][2])
            continue
        s.same("round trip", m[1], str(t["trip"]))
        s.value("window", m[2], t["window"])
        if t["waits"]:
            s.value("waits", m[3], t["waits"])
        else:
            s.same("waits", m[3], None)
    for name, n in zip(("Segments in", "Segments out", "Sent again"), now.segments):
        s.same(name, s.under(name), "%.0f" % n)
    bad = now.drops["ip_badcsum"] + now.drops["tcp_badcsum"]
    s.same("wrong checksum", (s.beside("Dropped, wrong checksum") or [None])[0], "%.0f" % bad)
    s.same("damaged", (s.beside("Dropped, damaged") or [None])[0], "%.0f" % (sum(now.drops.values()) - bad))
    s.same("neighbours", (s.beside("Neighbours (ARP)") or [None])[0], str(len(now.arp)))
    if not now.arp:
        s.text("None yet")
    for ip, mac, card, age in now.arp:
        s.same("neighbour " + ip, s.beside(ip), [mac])
        s.text("%s, heard %s s ago" % (card, age))


def model(s, now, sec):
    a = now.answers
    n, by, learned = a["questions"], a["by the model, with texts"], a["by the model, learned"]
    s.same("questions", (s.beside("Answers of tellme") or [None])[0], "1 question" if n == 1 else "%d questions" % n)
    s.same("with texts", s.under("With kappara's texts"), "%.0f%%" % (100 * by / n) if n else "–")
    s.same("learned", s.under("From what it learned"), "%.0f%%" % (100 * learned / n) if n else "–")
    for name, many in (("Model, with kappara's texts", by), ("Model, from what it learned", learned),
                       ("Without a model", a["without a model"]), ("tellme -m, the model alone", a["model alone"])):
        if many:
            s.same(name, (s.beside(name) or [None])[0], str(many))


CHECKS = {(0, 0): overview, (1, 0): cpu_load, (1, 1): cpu_threads, (2, 0): scheduler, (3, 0): memory,
          (3, 1): memory_kernel, (4, 0): files_stack, (4, 1): files_flow, (4, 2): files_snapshot,
          (5, 0): streams_open, (5, 1): streams_modules, (6, 0): network_traffic, (6, 1): network_connections, (7, 0): model,
          (7, 1): lambda s, now, sec: None}

# What stands there whatever kappara says, and what the app knows without asking it.
FIXED = re.compile("|".join([
    r"kappara|Processor|Scheduler|Memory|Streams|Network|Language model|Threads|Services|Cores|Files|Queues and messages",
    r"On for \d+ (s|min|h.*)\.  Version \d.*|Done|kappara Dashboard",
    r"Not there|Off|Ready|Reads|Writes|Without it tellme cannot answer\..*|›|Restart|Switch off",
    r"Your privacy|kappara collects nothing about you\..*|Open the privacy page",
    r"The last minute|All cores|Who uses the cores now|Now|In use, the last minute|60 s ago|now|0%|50%|100%",
    r"The kernel, in the last second|Thread|Priority|Time|Kind|Each|In use",
    r"The cores, and the threads in the run queues|Ready|[\d,]+× slower|● Program|● System call|● Kernel|○ Idle|Play|Snapshot",
    r"Stream head|Module|Driver|These are the names that push takes\..*|The number is what mknod takes.*",
    r"A program calls the layer at the top\.  Under each name stands the kernel's function that reads there\..*",
    r"Record|Recording|One step back|One step on|Tap Record, then Done, .*|kappara writes down each read and write .*",
    r"TCP and IP, since kappara started|Let other computers in|Off\.  When it is on, anyone.*",
    r"stty raw -echo; nc .*",
]) + "")


def main():
    names = sys.argv[2:] or list(NAMES.values())
    if len(sys.argv) < 2 or not set(names) <= {*NAMES.values(), *MORE_NAMES}:
        sys.exit(__doc__)
    done, bad, many, left_out, moving = {}, 0, 0, 0, 0
    for page, view, took, ms, texts, menu, now, was in looks(open(sys.argv[1], "rb").read()):
        if not now:
            left_out += 1
            continue
        s, sec = Screen(page, view, texts, menu), None
        if was:
            sec = Second(was, now, took)
            sec.was = was
            old = {n["name"]: n for n in was.nets}
            sec.nets = [(old.get(n["name"], n), n) for n in now.nets]
            old = {d["dev"]: d for d in was.disks}
            sec.disks = [old.get(d["dev"], d) for d in now.disks]
        CHECKS[page, view](s, now, sec)
        if s.moving:
            moving += 1
            continue
        for i, (_, _, t) in enumerate(texts):
            if sec and i not in s.seen and t not in VIEWS and not FIXED.fullmatch(t) and page != 7:
                s.fault('nobody has checked "%s"' % t)
        d = done.setdefault(s.name, [0, 0, [], 0])
        d[0] += 1
        d[1] += s.checks
        d[3] = max(d[3], ms)
        for f in s.faults:
            if f not in d[2]:
                d[2].append(f)
    for name in names + [name for name in done if name not in names]:
        looked, checks, faults, ms = done.get(name, (0, 0, [], 0))
        many += checks
        bad += len(faults) + (not looked)
        print("%-30s %3d looks, %3.0f ms at most, %5d comparisons, %s" % (
            name, looked, ms, checks, "%d faults" % len(faults) if faults else "all right" if looked else "NOT SEEN"))
        for f in faults[:12]:
            print("    " + f)
    if moving:
        print("%d looks at the Scheduler not compared: it was just opened, or a thread was still on its way" % moving)
    if left_out:
        print("%d looks not compared: an answer of kappara is missing" % left_out)
    print("check-screens: %d comparisons, %s" % (many, "%d faults" % bad if bad else "every number is the kernel's"))
    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
