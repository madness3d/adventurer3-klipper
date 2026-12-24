# SPDX-License-Identifier: AGPL-3.0-only
"""A fake printer in a temp directory (FFA3_ROOT) plus stub commands.

BusyBox ash may run its own applets instead of programs found in PATH, so the
prelude also defines a shell function for every stubbed command.
"""
import hashlib
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
BUSYBOX = shutil.which("busybox")
PACKAGES = ("libopenssl", "openssh-keygen", "openssh-server", "socat", "stm32flash")
PROGRAMS = ("klipper-mode", "mcu.sh", "start.sh", "bridge.sh")
KEY = "ssh-ed25519 AAAAC3NzaFAKEKEY user@example"

# not Flashforge's file: a small stand-in with the one line the installer needs
FAKE_AUTO_RUN = """#!/bin/sh
MACHINE=Adventurer3-Lite
echo fake boot script
#/opt/finder_rush/exe/finder-rush-mips -1 -D -qws
/opt/finder_rush/exe/finder-rush-mips -1 -qws > /dev/null &
"""
# the same for the Adventurer 3, whose stock software is started differently
FAKE_AUTO_RUN_A3 = """#!/bin/sh
MACHINE=Adventurer3
echo fake boot script of another model
/opt/PROGRAM/ffstartup-mipsle -f /opt/PROGRAM/ffstartup.cfg
"""
FAKE_DNSMASQ = "conf-file=/etc/dnsmasq.other\ndomain-needed\n"

STUBS = {
    "sleep": 'echo "gpio $(cat "$FFA3_ROOT"/sys/class/gpio/gpio19/value '
             '"$FFA3_ROOT"/sys/class/gpio/gpio39/value 2>/dev/null | tr "\\n" " ")" >> "$STATE/events"\n'
             "exec /bin/sleep 0.01",
    "ps": 'echo "  PID USER COMMAND"\n'
          'echo "  101 root /bin/sh /opt/klipper/bridge.sh"\n'
          'echo "  102 root /bin/sh /opt/klipper/bridge.sh"\n'
          'echo "  103 root /bin/sh /opt/klipper/start.sh"\n'
          'echo "  104 root /opt/klipper/ffui"',
    "kill": r"""echo "kill $*" >> "$STATE/events"
for p in "$@"; do
	case "$p" in -*|*[!0-9]*) continue ;; esac
	[ -e "$STATE/stubborn_$p" ] && [ "$1" != -9 ] && continue
	rm -rf "${FFA3_ROOT:?}/proc/$p"
done""",
    "killall": 'echo "killall $*" >> "$STATE/events"\n'
               'for n in "$@"; do\n'
               '  [ -e "$STATE/stubborn_$n" ] && [ "$1" != -9 ] && continue\n'
               '  rm -f "$STATE/proc_$n"\n'
               "done",
    "pidof": '[ -e "$STATE/proc_$1" ] && echo 200',
    "reboot": 'echo reboot >> "$STATE/events"',
    "sync": "true",
    "chown": "true",
    "netstat": "true",
    "ifconfig": "true",
    "df": 'echo "Filesystem 1K-blocks Used Available Use% Mounted on"\n'
          'echo "/dev/sda1 2000000 1 $(cat "$STATE/free") 1% /mnt"',
    "stm32flash": r'''echo "stm32flash $*" >> "$STATE/events"
chip=$(cat "$STATE/chip")
[ "$chip" = none ] && { echo "Failed to init device."; exit 1; }
case "$chip" in unknown:*) echo "Unknown/unsupported device (Device ID: ${chip#unknown:})"; exit 1 ;; esac
printf 'stm32flash 0.4\n\nInterface serial_posix: 57600 8E1\nVersion      : 0x10\n'
printf 'Device ID    : %s (High-density)\n' "$chip"
[ "$1" = -w ] || exit 0
n=$(cat "$STATE/writes" 2>/dev/null || echo 0); n=$((n + 1)); echo $n > "$STATE/writes"
[ $n -gt "$(cat "$STATE/fail_writes")" ]''',
    "opkg": r'''echo "opkg $1" >> "$STATE/events"
case "$1" in
install)
	shift
	for f in "$@"; do
		n=${f##*/}; n=${n%%_*}
		grep -q "^$n - " "$STATE/installed" || echo "$n - 1.0" >> "$STATE/installed"
	done
	[ -e "$STATE/opkg_drops" ] && sed -i "/^$(cat "$STATE/opkg_drops") - /d" "$STATE/installed"
	exit 255 ;;
list-installed) cat "$STATE/installed" ;;
esac''',
    "ssh-keygen": r'''while [ $# -gt 0 ]; do [ "$1" = -f ] && f=$2; shift; done
echo private > "$f"; echo public > "$f.pub"''',
}


def md5(data):
    return hashlib.md5(data).hexdigest()


def write(path, text, mode=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    if mode:
        path.chmod(mode)


class FakePrinter:
    def __init__(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="ffa3-test-")
        base = Path(self.tmp.name)
        self.root, self.state, self.stick = base / "root", base / "state", base / "stick"
        self.stubs = base / "stubs"
        self._make_stubs()
        self._make_root()
        self.set(chip="0x0414", fail_writes="0", free="1500000", installed="")

    def close(self):
        self.tmp.cleanup()

    def _make_stubs(self):
        prelude = ""
        for name, body in STUBS.items():
            write(self.stubs / name, f"#!/bin/sh\n{body}\n", 0o755)
            if name == "kill":
                prelude += f'kill() {{ if [ "$1" = -0 ]; then command kill "$@"; else "{self.stubs}/kill" "$@"; fi; }}\n'
            else:
                prelude += f'{name}() {{ "{self.stubs}/{name}" "$@"; }}\n'
        write(self.stubs / "prelude.sh", prelude)

    def _make_root(self):
        r = self.root
        write(r / "opt/auto_run.sh", FAKE_AUTO_RUN, 0o755)
        write(r / "etc/dnsmasq.conf", FAKE_DNSMASQ)
        write(r / "etc/passwd", "root:x:0:0:root:/root:/bin/ash\n")
        write(r / "etc/group", "root:x:0:\n")
        write(r / "proc/uptime", "12.34 5.00\n")
        write(r / "usr/sbin/sshd", "#!/bin/sh\nexit 0\n", 0o755)
        write(r / "etc/init.d/sshd",
              '#!/bin/sh\nmkdir -p "$FFA3_ROOT/etc/rc.d"; : > "$FFA3_ROOT/etc/rc.d/S50sshd"\n', 0o755)
        write(r / "etc/ssh/sshd_config", "")
        for name in ("mtd0", "mtd1", "mtd2", "mtd3", "mmcblk0boot0", "mmcblk0boot1", "mmcblk0p1", "fb0", "ttyS1"):
            write(r / "dev" / name, f"content of {name}\n")
        for pin, value in ((19, "1"), (39, "0"), (41, "sentinel")):
            write(r / f"sys/class/gpio/gpio{pin}/value", value)
        write(r / "sys/class/gpio/export", "")
        for d in ("tmp", "root", "opt/stm32"):
            (r / d).mkdir(parents=True, exist_ok=True)
        write(r / "opt/stm32/Adventurer3-ISP-STM-2.1.0-20210409.hex", ":00000001FF\n")

    def process(self, pid, exe="/bin/busybox", fd=None):
        """A /proc entry: what it runs and, optionally, one open file."""
        d = self.root / "proc" / str(pid)
        (d / "fd").mkdir(parents=True)
        (d / "exe").symlink_to(exe)
        if fd:
            (d / "fd/3").symlink_to(fd)

    def set(self, **values):
        for name, value in values.items():
            write(self.state / name, value)

    def events(self):
        path = self.state / "events"
        return path.read_text().splitlines() if path.exists() else []

    def run(self, script, *args, **env):
        environment = dict(os.environ, FFA3_ROOT=str(self.root), STATE=str(self.state),
                           FFA3_STOCK_MD5=md5(FAKE_AUTO_RUN.encode()),
                           FFA3_PRELUDE=str(self.stubs / "prelude.sh"), FFA3_SCRIPT=str(script),
                           PATH=f"{self.stubs}:{os.environ['PATH']}")
        environment.update(env)
        return subprocess.run(
            [BUSYBOX, "ash", "-c", '. "$FFA3_PRELUDE"; . "$FFA3_SCRIPT"', str(script), *args],
            env=environment, capture_output=True, text=True, timeout=30, stdin=subprocess.DEVNULL)

    # ---------- USB stick

    def make_stick(self, keys=KEY + "\n"):
        f = self.stick / "ffa3"
        shutil.copy(REPO / "printer/stick/flashforge_init.sh", self._dir(self.stick))
        shutil.copytree(REPO / "printer/stick/lib", f / "lib")
        for name in PROGRAMS:
            shutil.copy(REPO / "printer/opt-klipper" / name, self._dir(f / "opt-klipper"))
        write(f / "opt-klipper/ffui", "fake ui\n")
        for name in PACKAGES:
            write(f / "packages" / f"{name}_1.0_x.ipk", name)
        for name in ("working", "done", "stopped"):
            write(f / "screens" / f"{name}.img", f"screen {name}\n")
        lines = [f"{md5(p.read_bytes())}  {p.relative_to(f).as_posix()}\n"
                 for p in sorted(f.rglob("*")) if p.is_file()]
        write(f / "MANIFEST.md5", "".join(lines))
        write(f / "authorized_keys", keys)

    @staticmethod
    def _dir(path):
        path.mkdir(parents=True, exist_ok=True)
        return path

    def install(self, machine="Adventurer3-Lite"):
        done = self.run(self.stick / "flashforge_init.sh", machine, "000D")
        return done, (self.stick / "ffa3_result/RESULT.txt").read_text().strip()

    def snapshot(self):
        """Every file of the fake root except the display and /tmp."""
        return {p.relative_to(self.root).as_posix(): (p.read_bytes(), p.stat().st_mode)
                for p in self.root.rglob("*")
                if p.is_file() and p.relative_to(self.root).as_posix() != "dev/fb0"}

    # ---------- installed printer

    def klipper_mode(self, *args):
        return self.run(self.root / "opt/klipper/klipper-mode", *args)
