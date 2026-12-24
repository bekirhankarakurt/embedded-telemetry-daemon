#!/usr/bin/env bash
# Runs the installed systemd service with the configuration-file drop-in.
# Needs root via sudo and an installation in /usr/local. Meant for CI: it replaces
# /etc/embedded-telemetry-daemon.conf and leaves the unit installed.
# Usage: scripts/systemd_test.sh
set -euo pipefail

unit=embedded-telemetry-daemon
doc=/usr/local/share/doc/$unit
conf=/etc/$unit.conf
log=/var/log/embedded-telemetry/telemetry.jsonl
trap 'sudo journalctl -u $unit --no-pager -n 30' ERR

hardening() {
    systemctl show "$unit" -p DynamicUser -p NoNewPrivileges -p ProtectSystem -p ProtectHome -p PrivateTmp \
        -p PrivateDevices -p ProtectKernelTunables -p ProtectKernelModules -p ProtectControlGroups \
        -p RestrictAddressFamilies -p RestrictNamespaces -p LockPersonality -p MemoryDenyWriteExecute \
        -p SystemCallArchitectures -p CapabilityBoundingSet
}

sudo systemctl daemon-reload
before=$(hardening)
sudo install -m 644 "$doc/$unit.conf" "$conf"
sudo install -D -m 644 "$doc/config-file.conf" "/etc/systemd/system/$unit.service.d/config-file.conf"
sudo systemctl daemon-reload
sudo systemd-analyze verify "$unit.service"

# The drop-in must not change the sandbox.
echo "$before"
grep -qx 'ProtectSystem=strict' <<< "$before"
test "$(hardening)" = "$before"

# A value that differs from the unit's own options proves that the file is used.
sudo sed -i 's/^port = .*/port = 5077/' "$conf"
sudo systemctl start "$unit"
sleep 3
systemctl is-active "$unit"
sudo test -s "$log"
sudo journalctl -u "$unit" --no-pager | grep -F "udp=127.0.0.1:5077 (binary), log=$log"
sudo systemctl stop "$unit"
test "$(systemctl show "$unit" -p Result --value)" = success

# An invalid file stops the service for good, with the line in the journal.
echo 'port = 1' | sudo tee -a "$conf" > /dev/null
sudo systemctl start "$unit" || true
sleep 3
test "$(systemctl show "$unit" -p ExecMainStatus --value)" = 64
test "$(systemctl show "$unit" -p ActiveState --value)" = failed
test "$(systemctl show "$unit" -p NRestarts --value)" = 0
sudo journalctl -u "$unit" --no-pager | grep -F "duplicate key 'port'"
echo "systemd test passed"
