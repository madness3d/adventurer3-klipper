#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# The changes made to the printer. Each step can be run again safely.

PACKAGES="libopenssl openssh-keygen openssh-server socat stm32flash"
PROGRAMS="klipper-mode mcu.sh start.sh bridge.sh ffui"

# opkg's exit code is not trusted (a reinstall may return non-zero)
install_packages() {
	local pkg
	step opkg install "$P"/packages/*.ipk || log "opkg returned non-zero, verifying"
	for pkg in $PACKAGES; do
		opkg list-installed | grep -q "^$pkg - " || fail "package $pkg is not installed"
	done
}

# append the stick's keys; existing lines stay, no duplicates
add_keys() {
	local file="$R/root/.ssh/authorized_keys" line
	touch "$file" || return 1
	[ -z "$(tail -c 1 "$file")" ] || echo >> "$file"
	tr -d '\r' < "$P/authorized_keys" | while IFS= read -r line || [ -n "$line" ]; do
		case "$line" in ''|'#'*) continue ;; esac
		grep -qxF -e "$line" "$file" || printf '%s\n' "$line" >> "$file" || exit 1
	done
}

# own_dir DIR MODE
own_dir() {
	mkdir -p "$1" && chown root:root "$1" && chmod "$2" "$1"
}

host_keys() {
	local t key
	for t in ed25519 ecdsa rsa; do
		key="$R/etc/ssh/ssh_host_${t}_key"
		[ -s "$key" ] && continue
		# an empty or half-made key would make ssh-keygen ask before overwriting
		rm -f "$key" "$key.pub"
		step ssh-keygen -q -N '' -t $t -f "$key" || fail "cannot create the $t host key"
	done
}

# The init script is the one from the openssh-server package.
install_ssh() {
	own_dir "$R/root" 755 && own_dir "$R/root/.ssh" 700 || fail "cannot prepare /root/.ssh"
	add_keys && chown root:root "$R/root/.ssh/authorized_keys" &&
		chmod 600 "$R/root/.ssh/authorized_keys" || fail "cannot write authorized_keys"
	host_keys
	# sshd -t wants the directory that the init script makes at start
	mkdir -m 700 -p "$R/var/empty"
	step "$R/usr/sbin/sshd" -t || fail "the SSH server rejects its configuration"
	step "$R/etc/init.d/sshd" enable
	[ -e "$R/etc/rc.d/S50sshd" ] || fail "cannot enable the SSH server"
}

# no addresses handed out on the wired port
install_dhcp() {
	local conf="$R/etc/dnsmasq.conf"
	grep -qx 'no-dhcp-interface=br-lan' "$conf" && return 0
	if [ ! -f "$conf.stock" ]; then
		cp "$conf" "$conf.stock.new" && mv "$conf.stock.new" "$conf.stock" || fail "cannot keep a copy of dnsmasq.conf"
	fi
	cp "$conf" "$conf.new" || fail "cannot change dnsmasq.conf"
	[ -z "$(tail -c 1 "$conf.new")" ] || echo >> "$conf.new"
	echo 'no-dhcp-interface=br-lan' >> "$conf.new" && mv "$conf.new" "$conf" || fail "cannot change dnsmasq.conf"
	log "dnsmasq.conf changed"
}

# `enabled` is never created here; an existing one stays
install_programs() {
	local f dir="$R/opt/klipper"
	mkdir -p "$dir" || fail "cannot create /opt/klipper"
	for f in $PROGRAMS; do
		cp "$P/opt-klipper/$f" "$dir/$f.new" && chmod 755 "$dir/$f.new" && mv "$dir/$f.new" "$dir/$f" ||
			fail "cannot install $f"
	done
}

# six lines; install_boot_script counts on that
boot_lines() {
	printf '%s\n' \
		'# Klipper mode: with /opt/klipper/enabled the Flashforge UI is not started.' \
		'# Remove that file to go back to the stock software.' \
		'if [ -f /opt/klipper/enabled ]; then' \
		'	/opt/klipper/start.sh > /dev/null 2>&1 &' \
		'	exit 0' \
		'fi'
}

install_boot_script() {
	local f="$R/opt/auto_run.sh" at
	grep -q /opt/klipper/enabled "$f" && return 0
	# run_checks made sure that there is exactly one such line
	at=$(grep -En "$START_LINE" "$f" | cut -d: -f1)
	cp "$f" "$f.stock.new" && mv "$f.stock.new" "$f.stock" || fail "cannot keep a copy of auto_run.sh"
	{
		sed -n "1,$((at - 1))p" "$f"
		boot_lines
		sed -n "$at,\$p" "$f"
	} > "$f.new" || fail "cannot write the new auto_run.sh"
	sh -n "$f.new" 2>> "$LOG" && chmod 755 "$f.new" &&
		sed "$at,$((at + 5))d" "$f.new" | cmp -s - "$f" ||
		fail "the new auto_run.sh did not pass its checks"
	mv "$f.new" "$f" || fail "cannot replace auto_run.sh"
	log "auto_run.sh changed"
}
