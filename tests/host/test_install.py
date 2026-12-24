# SPDX-License-Identifier: AGPL-3.0-only
"""host/install.sh in a temp root."""
import os
import unittest

from stubs import ScriptCase

CONFIG = "root/home/maker/printer_data/config"
UNITS = "root/etc/systemd/system"
SCRIPT = "root/usr/local/bin/ffa3-autoconnect"
MOONRAKER = """[authorization]
trusted_clients:
    10.0.0.0/8
[octoprint_compat]
"""
HINT = "If the printer is plugged straight into this computer, use --direct"


class InstallCase(ScriptCase):
    def setUp(self):
        super().setUp()
        self.routes = self.write("routes")
        self.addresses = self.write("addresses")
        self.connections = self.write("connections", "Home Wi-Fi\n")
        self.stub("id", "echo 0")
        self.stub("getent", '[ "$2" = maker ] && echo "maker:x:1000:1000::/home/maker:/bin/bash"')
        self.stub("ip", f'case "$*" in "route show default") cat "{self.routes}";;'
                        f' *"addr show"*) cat "{self.addresses}";; esac')
        self.stub("nmcli", f'''case "$*" in
  "-t -f NAME connection show") cat "{self.connections}";;
  "connection add"*) echo ffa3-printer >>"{self.connections}";;
  "connection delete"*) sed -i "/^$3\\$/d" "{self.connections}";;
esac''')
        for name in ("systemctl", "apt-get", "chown", "socat", "ping"):
            self.stub(name)
        self.interface("eth0")
        self.interface("lo", kind=772, device=False)
        self.write(f"{CONFIG}/fluidd.cfg")
        self.write(f"{CONFIG}/moonraker.conf", MOONRAKER)

    def interface(self, name, kind=1, device=True, wireless=None):
        base = f"root/sys/class/net/{name}"
        self.write(f"{base}/type", f"{kind}\n")
        if device:
            os.makedirs(os.path.join(self.tmp, base, "device"))
        if wireless:
            os.makedirs(os.path.join(self.tmp, base, wireless))

    def install(self, *args, code=0):
        run = self.script("host/install.sh", "--user", "maker", *args,
                          FFA3_ROOT=os.path.join(self.tmp, "root"))
        self.assertEqual(run.returncode, code, run.stdout + run.stderr)
        return run.stdout + run.stderr

    def exists(self, path):
        return os.path.exists(os.path.join(self.tmp, path))

    def tree(self):
        found = {}
        for base, _, files in os.walk(os.path.join(self.tmp, "root")):
            for name in files:
                path = os.path.join(base, name)
                with open(path) as f:
                    found[path] = f.read()
        return found


class Install(InstallCase):
    def test_fresh_install(self):
        out = self.install()
        self.assertNotIn("warning", out)
        self.assertTrue(os.access(os.path.join(self.tmp, SCRIPT), os.X_OK))
        bridge = self.read(f"{UNITS}/ffa3-mcu-bridge.service")
        self.assertIn("User=maker\n", bridge)
        self.assertIn("dev eth0\n", bridge)
        auto = self.read(f"{UNITS}/ffa3-autoconnect.service")
        self.assertIn("--interface eth0\n", auto)
        self.assertNotIn("@", bridge + auto)
        self.assertIn("[include fluidd.cfg]", self.read(f"{CONFIG}/printer.cfg"))
        self.assertTrue(self.exists(f"{CONFIG}/variables.cfg"))
        self.assertTrue(self.calls("chown maker: "))
        self.assertIn("systemctl enable --now ffa3-mcu-bridge.service ffa3-autoconnect.service",
                      self.calls())
        self.assertIn("systemctl restart klipper.service", self.calls())
        self.assertEqual(self.calls("apt-get"), [])

    def test_missing_socat_is_installed(self):
        os.remove(os.path.join(self.bin, "socat"))
        self.install()
        self.assertEqual(self.calls("apt-get"), ["apt-get install -y socat"])

    def test_existing_printer_cfg_is_kept(self):
        self.write(f"{CONFIG}/printer.cfg", "mine\n")
        self.assertIn("--replace-config", self.install())
        self.assertEqual(self.read(f"{CONFIG}/printer.cfg"), "mine\n")

    def test_replace_config_backs_up(self):
        self.write(f"{CONFIG}/printer.cfg", "mine\n")
        self.install("--replace-config")
        self.assertIn("/run/ffa3/mcu", self.read(f"{CONFIG}/printer.cfg"))
        names = os.listdir(os.path.join(self.tmp, CONFIG))
        backups = [n for n in names if n.startswith("printer.cfg.bak-ffa3-")]
        self.assertEqual(len(backups), 1)
        self.assertRegex(backups[0], r"bak-ffa3-\d{8}-\d{6}$")
        self.assertEqual(self.read(f"{CONFIG}/{backups[0]}"), "mine\n")

    def test_mainsail_include(self):
        os.remove(os.path.join(self.tmp, CONFIG, "fluidd.cfg"))
        self.write(f"{CONFIG}/mainsail.cfg")
        self.install()
        cfg = self.read(f"{CONFIG}/printer.cfg")
        self.assertIn("\n[include mainsail.cfg]\n", cfg)
        self.assertNotIn("[include fluidd.cfg]", cfg)

    def test_no_web_interface_warns(self):
        os.remove(os.path.join(self.tmp, CONFIG, "fluidd.cfg"))
        self.assertIn("no fluidd.cfg or mainsail.cfg", self.install())

    def test_other_config_dir_moves_variables_path(self):
        other = os.path.join(self.tmp, "root/home/maker/printer_1_data/config")
        os.makedirs(other)
        self.install("--config-dir", other)
        self.assertIn("filename: /home/maker/printer_1_data/config/variables.cfg",
                      self.read("root/home/maker/printer_1_data/config/printer.cfg"))

    def test_moonraker_is_only_warned_about(self):
        self.write(f"{CONFIG}/moonraker.conf", "[authorization]\n#  10.0.0.0/8\n")
        out = self.install()
        self.assertIn("trusted_clients", out)
        self.assertIn("[octoprint_compat]", out)
        self.assertEqual(self.read(f"{CONFIG}/moonraker.conf"), "[authorization]\n#  10.0.0.0/8\n")

    def test_dry_run_changes_nothing(self):
        self.write(f"{CONFIG}/printer.cfg", "mine\n")
        os.remove(os.path.join(self.bin, "socat"))
        self.stub("id", "echo 1000")  # no root needed
        before = self.tree()
        out = self.install("--dry-run", "--replace-config", "--direct")
        self.assertEqual(self.tree(), before)
        self.assertIn("would run: apt-get install -y socat", out)
        self.assertIn("would run: nmcli connection add", out)
        for command in ("apt-get", "chown", "nmcli connection add", "systemctl enable",
                        "systemctl restart", "systemctl daemon-reload"):
            self.assertEqual(self.calls(command), [], command)

    def test_needs_root(self):
        self.stub("id", "echo 1000")
        self.assertIn("run with sudo", self.install(code=1))

    def test_uninstall(self):
        self.install("--direct")
        self.install("--uninstall")
        for path in (SCRIPT, f"{UNITS}/ffa3-mcu-bridge.service",
                     f"{UNITS}/ffa3-autoconnect.service"):
            self.assertFalse(self.exists(path), path)
        self.assertTrue(self.exists(f"{CONFIG}/printer.cfg"))
        self.assertIn("systemctl disable --now ffa3-mcu-bridge.service", self.calls())
        self.assertIn("nmcli connection delete ffa3-printer", self.calls())
        self.assertEqual(self.read("connections"), "Home Wi-Fi\n")


class Interfaces(InstallCase):
    def test_usb_adapter_names_and_virtual_ones(self):
        os.rename(os.path.join(self.tmp, "root/sys/class/net/eth0"),
                  os.path.join(self.tmp, "root/sys/class/net/enx001122334455"))
        for name in ("docker0", "br-1a2b", "veth12", "tun0"):
            self.interface(name, device=False)
        self.interface("wlan0", wireless="wireless")
        self.interface("wlx99", wireless="phy80211")
        self.assertIn("interface enx001122334455,", self.install())

    def test_each_common_name_is_found(self):
        for name in ("end0", "enp1s0"):
            with self.subTest(name=name):
                base = os.path.join(self.tmp, "root/sys/class/net")
                current = [n for n in ("eth0", "end0") if os.path.exists(os.path.join(base, n))][0]
                os.rename(os.path.join(base, current), os.path.join(base, name))
                self.assertIn(f"interface {name},", self.install())
                os.rename(os.path.join(base, name), os.path.join(base, current))

    def test_several_interfaces_is_an_error(self):
        self.interface("enx001122334455")
        out = self.install(code=1)
        self.assertIn("several wired interfaces (enx001122334455 eth0)", out)
        self.assertFalse(self.exists(SCRIPT))
        self.assertIn("interface eth0,", self.install("--interface", "eth0"))

    def test_none_is_an_error(self):
        os.remove(os.path.join(self.tmp, "root/sys/class/net/eth0/type"))
        self.assertIn("no wired Ethernet interface", self.install(code=1))


class DirectLink(InstallCase):
    def test_creates_one_connection_and_modifies_it_later(self):
        self.install("--direct")
        add = self.calls("nmcli connection add")
        self.assertEqual(len(add), 1)
        for setting in ("con-name ffa3-printer", "ifname eth0",
                        "connection.interface-name eth0", "connection.autoconnect yes",
                        "ipv4.method manual", "ipv4.addresses 10.10.100.2/24",
                        "ipv4.never-default yes", "ipv6.method disabled"):
            self.assertIn(setting, add[0])
        self.install("--direct")
        self.assertEqual(len(self.calls("nmcli connection add")), 1)
        self.assertEqual(len(self.calls("nmcli connection modify ffa3-printer ")), 1)
        self.assertEqual(self.read("connections"), "Home Wi-Fi\nffa3-printer\n")
        self.assertFalse([c for c in self.calls("nmcli") if "Wi-Fi" in c or "wlan" in c])

    def test_refuses_the_interface_with_the_default_route(self):
        self.write("routes", "default via 192.0.2.1 dev eth0 proto dhcp metric 100\n")
        out = self.install("--direct", code=1)
        self.assertIn("carries the default route", out)
        self.assertEqual(self.calls("nmcli"), [])
        self.assertFalse(self.exists(SCRIPT))
        self.assertFalse(self.exists(f"{CONFIG}/printer.cfg"))

    def test_refuses_when_routes_cannot_be_read(self):
        self.stub("ip", "exit 1")
        self.assertIn("cannot read the routing table", self.install("--direct", code=1))
        self.assertEqual(self.calls("nmcli"), [])

    def test_default_route_on_wifi_is_fine(self):
        self.write("routes", "default via 192.0.2.1 dev wlan0 proto dhcp\n")
        self.install("--direct")
        self.assertEqual(len(self.calls("nmcli connection add")), 1)

    def test_without_network_manager(self):
        self.stub("systemctl", '[ "$1" != is-active ]')
        self.assertIn("NetworkManager is not running", self.install("--direct"))
        self.assertEqual(self.calls("nmcli connection add"), [])

    def test_hint_without_direct(self):
        self.assertIn(HINT, self.install())
        self.write("addresses", "2: eth0    inet 10.10.100.2/24 scope global eth0\n")
        self.assertIn(HINT, self.install())  # our own address does not count

    def test_no_hint_on_a_network_interface(self):
        self.write("addresses", "2: eth0    inet 192.0.2.7/24 scope global eth0\n")
        self.assertNotIn(HINT, self.install())
        self.write("addresses", "")
        self.write("routes", "default via 192.0.2.1 dev eth0\n")
        self.assertNotIn(HINT, self.install())


if __name__ == "__main__":
    unittest.main()
