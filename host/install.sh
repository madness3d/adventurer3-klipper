#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# Sets up the host side for the Adventurer 3 Lite (Debian, Raspberry Pi OS, Armbian).
# Klipper, Moonraker and Fluidd or Mainsail must already be installed (e.g. with KIAUH).
set -euo pipefail

SRC=$(cd "$(dirname "$0")" && pwd)
R="${FFA3_ROOT:-}"   # prefix of every system path, for the tests
UNIT_DIR="$R/etc/systemd/system"
SCRIPT="$R/usr/local/bin/ffa3-autoconnect"
SERVICES=(ffa3-mcu-bridge.service ffa3-autoconnect.service)
CONNECTION=ffa3-printer
HOST_ADDRESS=10.10.100.2/24

INTERFACE="" USER_NAME="${SUDO_USER:-}" CONFIG_DIR=""
DIRECT=0 REPLACE=0 DRY=0 UNINSTALL=0

usage() {
    cat <<USAGE
usage: sudo host/install.sh [options]
  --interface NAME   Ethernet port towards the printer (default: the only wired one)
  --user NAME        user that runs Klipper (default: the user who ran sudo)
  --config-dir DIR   Klipper config folder (default: ~USER/printer_data/config)
  --direct           the printer is plugged straight into this computer
  --replace-config   install our printer.cfg over an existing one (a backup is kept)
  --dry-run          print every action, change nothing
  --uninstall        remove the services, the script and the $CONNECTION connection; keep the configs
USAGE
}

die() { echo "error: $*" >&2; exit 1; }
warn() { echo "warning: $*" >&2; }

run() {
    if [ "$DRY" = 1 ]; then echo "would run: $*"; else "$@"; fi
}

parse_args() {
    while [ $# -gt 0 ]; do
        case "$1" in
            --interface|--user|--config-dir)
                [ $# -ge 2 ] || die "$1 needs a value"
                case "$1" in
                    --interface) INTERFACE=$2 ;;
                    --user) USER_NAME=$2 ;;
                    --config-dir) CONFIG_DIR=$2 ;;
                esac
                shift ;;
            --direct) DIRECT=1 ;;
            --replace-config) REPLACE=1 ;;
            --dry-run) DRY=1 ;;
            --uninstall) UNINSTALL=1 ;;
            -h|--help) usage; exit 0 ;;
            *) usage >&2; die "unknown option $1" ;;
        esac
        shift
    done
}

check_root() {
    [ "$DRY" = 1 ] || [ "$(id -u)" = 0 ] || die "run with sudo (or add --dry-run)"
}

is_wired() { # physical Ethernet: has a device, type 1, not wireless
    local d="$R/sys/class/net/$1"
    [ -e "$d/device" ] && [ ! -e "$d/wireless" ] && [ ! -e "$d/phy80211" ] &&
        [ "$(cat "$d/type" 2>/dev/null)" = 1 ]
}

find_interface() {
    local found=() path name
    if [ -n "$INTERFACE" ]; then
        [ -e "$R/sys/class/net/$INTERFACE" ] || die "no network interface called $INTERFACE"
    else
        for path in "$R"/sys/class/net/*; do
            name=${path##*/}
            if is_wired "$name"; then found+=("$name"); fi
        done
        [ ${#found[@]} -gt 0 ] || die "no wired Ethernet interface found: use --interface NAME"
        [ ${#found[@]} = 1 ] || die "several wired interfaces (${found[*]}): use --interface NAME"
        INTERFACE=${found[0]}
    fi
    [[ $INTERFACE =~ ^[A-Za-z0-9_.:-]+$ ]] || die "unusable interface name: $INTERFACE"
}

find_user_and_config() {
    local entry home
    [ -n "$USER_NAME" ] || die "cannot tell which user runs Klipper: use --user NAME"
    [[ $USER_NAME =~ ^[A-Za-z0-9_.-]+$ ]] || die "unusable user name: $USER_NAME"
    entry=$(getent passwd "$USER_NAME") || die "no such user: $USER_NAME"
    home=$(echo "$entry" | cut -d: -f6)
    DEFAULT_CONFIG_DIR="$R$home/printer_data/config"
    CONFIG_DIR=${CONFIG_DIR:-$DEFAULT_CONFIG_DIR}
    CONFIG_DIR=${CONFIG_DIR%/}
    [ -d "$CONFIG_DIR" ] || die "config folder $CONFIG_DIR not found: install Klipper first or use --config-dir"
}

have_klipper() { systemctl cat klipper.service >/dev/null 2>&1; }

install_packages() {
    local missing=()
    command -v socat >/dev/null || missing+=(socat)
    command -v ping >/dev/null || missing+=(iputils-ping)
    [ ${#missing[@]} = 0 ] || run apt-get install -y "${missing[@]}"
}

install_file() { # source destination mode
    run install -D -m "$3" "$1" "$2"
}

render_unit() { # unit name
    local dest="$UNIT_DIR/$1"
    if [ "$DRY" = 1 ]; then
        echo "would write $dest (user $USER_NAME, interface $INTERFACE)"
        return
    fi
    mkdir -p "$UNIT_DIR"
    sed -e "s|@USER@|$USER_NAME|g" -e "s|@INTERFACE@|$INTERFACE|g" "$SRC/services/$1.in" >"$dest"
    chmod 644 "$dest"
}

give_to_user() { run chown "$USER_NAME:" "$1"; }

client_include() { # prints the web interface's include file, or nothing
    if [ -e "$CONFIG_DIR/fluidd.cfg" ]; then echo fluidd.cfg
    elif [ -e "$CONFIG_DIR/mainsail.cfg" ]; then echo mainsail.cfg
    fi
}

write_printer_cfg() {
    local cfg="$CONFIG_DIR/printer.cfg" backup include edits=()
    if [ -e "$cfg" ] && [ "$REPLACE" = 0 ]; then
        echo "keeping your $cfg (to install ours, with a backup of yours: add --replace-config)"
        return
    fi
    if [ -e "$cfg" ]; then
        backup="$cfg.bak-ffa3-$(date +%Y%m%d-%H%M%S)"
        run cp -p "$cfg" "$backup"
        give_to_user "$backup"
    fi
    include=$(client_include)
    if [ -z "$include" ]; then
        warn "no fluidd.cfg or mainsail.cfg in $CONFIG_DIR: Klipper will not start until one is there"
    elif [ "$include" != fluidd.cfg ]; then
        edits+=(-e "s|^\[include fluidd.cfg\]|[include $include]|")
    fi
    if [ "$CONFIG_DIR" != "$DEFAULT_CONFIG_DIR" ]; then
        edits+=(-e "s|^filename: ~/printer_data/config/variables.cfg|filename: ${CONFIG_DIR#"$R"}/variables.cfg|")
    fi
    if [ "$DRY" = 1 ]; then
        echo "would write $cfg${include:+ (includes $include)}"
    else
        sed -e '' "${edits[@]}" "$SRC/config/printer.cfg" >"$cfg"
        chmod 644 "$cfg"
    fi
    give_to_user "$cfg"
}

create_variables() {
    local file="$CONFIG_DIR/variables.cfg"
    [ -e "$file" ] && return
    run touch "$file"
    give_to_user "$file"
}

check_moonraker() {
    local conf="$CONFIG_DIR/moonraker.conf"
    if [ ! -e "$conf" ]; then
        warn "$conf not found: check that Moonraker trusts 10.10.100.0/24 and has [octoprint_compat]"
        return
    fi
    grep -Eq '^[^#;]*\b10\.(0\.0\.0/8|10\.0\.0/16|10\.100\.0/24)' "$conf" ||
        warn "moonraker.conf: add 10.10.100.0/24 to trusted_clients under [authorization] (the touch screen needs it)"
    grep -Eq '^\[octoprint_compat\]' "$conf" ||
        warn "moonraker.conf: add [octoprint_compat] so that OrcaSlicer can upload"
}

# Output is captured first: piping into grep -q under pipefail could hide a match.
has_default_route() {
    local routes
    routes=$(ip route show default) || die "cannot read the routing table (ip route show default)"
    grep -Eq " dev ${INTERFACE//./\\.}( |\$)" <<<"$routes"
}

has_other_address() {
    local addresses
    addresses=$(ip -4 -o addr show dev "$INTERFACE" scope global) || return 1
    addresses=$(grep -v " ${HOST_ADDRESS} " <<<"$addresses") || return 1
    grep -q ' inet ' <<<"$addresses"
}

# --direct takes the interface over for the printer alone: never do that to the network link
check_link_choice() {
    if has_default_route; then
        [ "$DIRECT" = 0 ] ||
            die "$INTERFACE carries the default route (your home network). --direct would cut this computer off; choose the printer's port with --interface NAME."
    elif [ "$DIRECT" = 0 ] && ! has_other_address; then
        echo "If the printer is plugged straight into this computer, use --direct"
    fi
}

connection_exists() {
    local names
    command -v nmcli >/dev/null || return 1
    names=$(nmcli -t -f NAME connection show 2>/dev/null) || return 1
    grep -qx "$CONNECTION" <<<"$names"
}

setup_direct_link() {
    if ! systemctl is-active --quiet NetworkManager; then
        echo "NetworkManager is not running: give $INTERFACE the fixed address $HOST_ADDRESS"
        echo "in your network settings (no gateway, no DNS)."
        return
    fi
    local settings=(connection.interface-name "$INTERFACE" connection.autoconnect yes
        connection.autoconnect-priority 10 ipv4.method manual ipv4.addresses "$HOST_ADDRESS"
        ipv4.never-default yes ipv6.method disabled)
    if connection_exists; then
        run nmcli connection modify "$CONNECTION" "${settings[@]}"
    else
        run nmcli connection add type ethernet con-name "$CONNECTION" ifname "$INTERFACE" "${settings[@]}"
    fi
    run nmcli connection up "$CONNECTION" ||
        warn "could not activate $CONNECTION yet: it starts when the printer is on and connected"
}

uninstall() {
    local unit
    for unit in "${SERVICES[@]}"; do
        [ -e "$UNIT_DIR/$unit" ] || continue
        run systemctl disable --now "$unit"
        run rm -f "$UNIT_DIR/$unit"
    done
    run rm -f "$SCRIPT"
    if connection_exists; then run nmcli connection delete "$CONNECTION"; fi
    run systemctl daemon-reload
    echo "Removed. Your Klipper configs are unchanged."
}

install_all() {
    local unit
    find_user_and_config
    find_interface
    check_link_choice
    have_klipper || warn "klipper.service not found: install Klipper (for example with KIAUH)"
    echo "user $USER_NAME, interface $INTERFACE, config $CONFIG_DIR"
    install_packages
    install_file "$SRC/ffa3-autoconnect.py" "$SCRIPT" 755
    for unit in "${SERVICES[@]}"; do render_unit "$unit"; done
    write_printer_cfg
    create_variables
    check_moonraker
    if [ "$DIRECT" = 1 ]; then setup_direct_link; fi
    run systemctl daemon-reload
    run systemctl enable --now "${SERVICES[@]}"
    run systemctl restart "${SERVICES[@]}"   # a repeated install must use the new files
    if have_klipper; then run systemctl restart klipper.service; fi
    echo "Next: 1. build the motion controller firmware: host/build-mcu-firmware.sh"
    echo "      2. copy it to the printer and turn Klipper mode on (the script prints the commands)"
    echo "      3. measure the nozzle height on the screen: Calibrate > Nozzle height"
}

main() {
    parse_args "$@"
    check_root
    if [ "$UNINSTALL" = 1 ]; then uninstall; else install_all; fi
}

main "$@"
