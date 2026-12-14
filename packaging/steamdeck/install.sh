#!/bin/bash
# Installs the airplane build of DeckTX for the current user on a Steam Deck (SteamOS).
# Run from Desktop Mode in Konsole:  bash ~/Downloads/DeckTX-airplane/install.sh
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
dest="$HOME/Applications/DeckTX"

echo "Installing DeckTX to $dest ..."
mkdir -p "$dest"
install -m 755 "$here/DeckTX" "$dest/DeckTX"
cp "$here/LICENSE" "$here/README.txt" "$dest/"
for extra in decktx-airplane.patch THIRD-PARTY-NOTICES.txt; do
    [ -f "$here/$extra" ] && cp "$here/$extra" "$dest/"
done
# DeckTX updates itself in place from now on (see README.txt).

# App menu entry. In Desktop Mode, right-click it in the app launcher and choose "Add to Steam".
mkdir -p "$HOME/.local/share/applications"
cat > "$HOME/.local/share/applications/decktx.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=DeckTX
Comment=Steam Deck RC transmitter (airplane throttle build)
Exec=$dest/DeckTX --fullscreen
Icon=input-gaming
Terminal=false
Categories=Utility;
EOF

# Serial port access: TX modules show up as /dev/ttyUSB* or /dev/ttyACM*, which on SteamOS
# belong to the "uucp" group. The deck user needs to be in that group to open them.
group=uucp
getent group uucp >/dev/null || group=dialout
if id -nG "$USER" | tr ' ' '\n' | grep -qx "$group"; then
    echo "Serial port access: already set up (member of '$group')."
else
    echo
    echo "Giving $USER access to serial ports (group '$group')."
    echo "This needs your sudo password. If you have never set one, press Ctrl+C,"
    echo "run 'passwd' to create one, then run this installer again."
    sudo usermod -aG "$group" "$USER"
    echo "Done. Restart the Steam Deck once so this takes effect."
fi

echo
echo "DeckTX is installed. Find it in the app launcher under Utilities, or run:"
echo "  $dest/DeckTX"
