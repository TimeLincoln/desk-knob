#!/bin/bash
# Install the desk knob's PC program for the current user.
#   ./install.sh              install, or update after a git pull
#   ./install.sh --update     the same, without asking for a password (what the settings window uses)
#   ./install.sh --uninstall  remove it (your settings stay in ~/.config/desk-knob.json)
set -euo pipefail
cd "$(dirname "$0")"
APP=~/.local/share/desk-knob
UNIT=~/.config/systemd/user/knob-stats.service
DESKTOP=~/.local/share/applications/local.desk_knob.Settings.desktop
ICON=~/.local/share/icons/hicolor/scalable/apps/local.desk_knob.Settings.svg
RULE=/etc/udev/rules.d/70-desk-knob.rules

[ "$(id -u)" != 0 ] || { echo "Run this as yourself, not with sudo. It asks for your password when needed."; exit 1; }

if [ "${1:-}" = --uninstall ]; then
  systemctl --user disable --now knob-stats knob-claude 2>/dev/null || true
  rm -f "$UNIT" "$(dirname "$UNIT")/knob-claude.service" "$DESKTOP" "$ICON"
  [ ! -f "$APP/knob_claude.py" ] || python3 "$APP/knob_claude.py" disconnect  # or Claude Code would look for a program that is gone
  [ ! -d "$APP" ] || find "$APP" -mindepth 1 -maxdepth 1 ! -name whisper ! -name voice -exec rm -rf {} +
  rmdir "$APP" 2>/dev/null || [ ! -d "$APP/whisper" ] || echo "Kept the speech recognition in $APP/whisper; delete it if you don't need it."
  [ ! -d "$APP/voice" ] || echo "Kept the voice that reads answers aloud in $APP/voice; delete it if you don't need it."
  systemctl --user daemon-reload
  echo "Removed. To also remove the USB permission: sudo rm $RULE"
  exit 0
fi

if ! /usr/bin/python3 -c 'import gi; gi.require_version("Gtk", "4.0"); gi.require_version("Adw", "1")' 2>/dev/null; then
  echo "Missing: Python 3 with GTK 4 and libadwaita. Install them and run this again:"
  echo "  Arch, Manjaro:   sudo pacman -S python-gobject gtk4 libadwaita"
  echo "  Debian, Ubuntu:  sudo apt install python3-gi gir1.2-gtk-4.0 gir1.2-adw-1"
  echo "  Fedora:          sudo dnf install python3-gobject gtk4 libadwaita"
  exit 1
fi
need() { command -v "$1" >/dev/null || echo "Note: $1 not found, so $2 will not work."; }
need wpctl "showing the volume (WirePlumber)"
need pactl "showing volume changes straight away (libpulse / pulseaudio-utils)"
need pw-play "the alarm sound (PipeWire)"
need notify-send "alarm notifications on the PC (libnotify)"

if ! cmp -s host/70-desk-knob.rules "$RULE"; then
  if [ "${1:-}" = --update ]; then
    echo "Note: the USB permission rule changed. Run ./install.sh from a terminal to update it."
  else
    echo "Giving the logged-in user access to the knob's serial port (needs your password):"
    sudo install -m 644 host/70-desk-knob.rules "$RULE"
    sudo udevadm control --reload
    sudo udevadm trigger --subsystem-match=tty
  fi
fi

mkdir -p "$APP" "$(dirname "$UNIT")" "$(dirname "$DESKTOP")" "$(dirname "$ICON")"
install -m 644 art/desk-knob-45-right-30-leanback.svg "$ICON"
install -m 644 host/knob_stats.py host/knob_claude.py host/knob_assistant.py host/knob_lan.py host/knob_config.py host/knob_settings.py host/knob_update.py host/knob_version.py host/knob_setup.py host/knob_setup_window.py host/setup-knob.png host/setup-turn.png "$APP/"
rm -f "$UNIT"  # it may be a link into a checkout
install -m 644 host/knob-stats.service "$UNIT"
if [ -x "$APP/whisper/src/build/bin/whisper-cli" ]; then  # Claude on the knob: see docs/claude.md
  install -m 644 host/knob-claude.service "$(dirname "$UNIT")/"
  systemctl --user daemon-reload
  systemctl --user enable knob-claude 2>/dev/null
  systemctl --user restart knob-claude
fi
cat > "$DESKTOP" <<END
[Desktop Entry]
Type=Application
Name=Desk Knob
Comment=Alarms, timer and settings for the desk knob
Exec=/usr/bin/python3 "$APP/knob_settings.py"
Icon=local.desk_knob.Settings
Categories=Utility;
END
systemctl --user daemon-reload
systemctl --user enable knob-stats 2>/dev/null
systemctl --user restart knob-stats
echo "Installed. It starts by itself when you log in. Open \"Desk Knob\" from your apps for the settings."
