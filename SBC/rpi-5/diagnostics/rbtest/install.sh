#!/bin/bash
#-----------------------------------------------------------------------------
# Install rbtest: the board diagnostics for the Radioberry on the Raspberry Pi 5.
#
# Builds rbtest on the Pi and installs:
#   /usr/local/bin/rbtest
#   /usr/local/share/rbtest/images/rbdiag_cl016.rbf and rbdiag_cl025.rbf
#
# Usage (from this folder):  sudo bash install.sh
#-----------------------------------------------------------------------------

cd "$(dirname "$0")" || exit 1

if [ "$(id -u)" -ne 0 ]; then
	echo "Run this script with sudo: sudo bash install.sh"
	exit 1
fi

if ! tr -d '\0' < /proc/device-tree/compatible 2>/dev/null | grep -q "bcm2712"; then
	echo "rbtest is for the Raspberry Pi 5 only."
	exit 1
fi

for v in cl016 cl025; do
	if [ ! -f "images/rbdiag_$v.rbf" ]; then
		echo "images/rbdiag_$v.rbf is missing; without the test gateware rbtest cannot test anything."
		exit 1
	fi
done

if ! command -v gcc > /dev/null || ! command -v make > /dev/null; then
	echo "--- Installing build-essential"
	apt-get update && apt-get -y install build-essential || exit 1
fi

# Remove Windows line endings (CRLF), in case the folder was copied via Windows.
sed -i 's/\r$//' Makefile

echo "--- Building rbtest"
make clean > /dev/null
if ! make; then
	echo "Building rbtest failed."
	exit 1
fi

echo "--- Installing rbtest"
make install || exit 1

echo ""
echo "============================================"
echo "rbtest $(/usr/local/bin/rbtest -V | cut -d' ' -f2) is installed."
echo ""
echo "Test the board:      sudo rbtest"
echo "Report to share:     sudo rbtest --forum -j report.json"
echo "Watch the clock:     sudo rbtest --monitor"
echo "All options:         rbtest -h"
echo ""
echo "rbtest stops the Radioberry driver for the test"
echo "and restarts it afterwards (with the normal gateware)."
echo "============================================"
exit 0
