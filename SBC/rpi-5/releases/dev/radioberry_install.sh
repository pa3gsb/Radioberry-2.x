#!/bin/bash

#-----------------------------------------------------------------------------
# Radioberry software installation for the Raspberry Pi 5 (RP1-PIO mode).
#
# Installs: gateware, kernel driver + device tree overlay, firmware and the
# radioberry service. Soapy and piHPSDR are not part of this script.
#-----------------------------------------------------------------------------

if [ ! -d "/proc/device-tree" ] || ! tr -d '\0' < /proc/device-tree/compatible 2>/dev/null | grep -q "bcm2712"; then
	echo "This script is for the Raspberry Pi 5 only."
	echo "For the Raspberry Pi 4 use SBC/rpi-4/releases/dev/radioberry_install.sh"
	exit 1
fi

#-----------------------------------------------------------------------------
# Linux version check.
#
# The driver needs the standard rp1-pio driver with the RX DMA copy fix.
# MIN_KERNEL is the oldest kernel that is known to work.
MIN_KERNEL="6.18.60"	# tested with 6.18.60+rpt-rpi-2712

KERNEL_RELEASE=$(uname -r)
KERNEL_VERSION=${KERNEL_RELEASE%%[+-]*}

function version_ge {
	[ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -n1)" = "$2" ]
}

LINUX_OK=true

if [ "$(uname -m)" != "aarch64" ]; then
	echo "Linux check: a 64-bit Raspberry Pi OS (aarch64) is required; found $(uname -m)."
	LINUX_OK=false
fi

if [[ "$KERNEL_RELEASE" != *2712* ]]; then
	echo "Linux check: the Pi 5 kernel (rpi-2712) is required; found $KERNEL_RELEASE."
	echo "             Remove kernel=kernel8.img from config.txt if it is set."
	LINUX_OK=false
fi

if ! version_ge "$KERNEL_VERSION" "$MIN_KERNEL"; then
	echo "Linux check: kernel $MIN_KERNEL or newer is required; found $KERNEL_VERSION."
	echo "             Update with: sudo apt update && sudo apt full-upgrade && sudo reboot"
	LINUX_OK=false
fi

if ! modinfo rp1_pio > /dev/null 2>&1; then
	echo "Linux check: the kernel module rp1_pio is not available in this kernel."
	LINUX_OK=false
fi

if [ "$LINUX_OK" = false ]; then
	echo ""
	echo "This Linux version is not supported by the Radioberry Pi 5 driver."
	exit 1
fi

if [ -f /etc/os-release ]; then
	. /etc/os-release
fi
echo "Linux check OK: ${PRETTY_NAME:-unknown}, kernel $KERNEL_RELEASE"

echo ""
echo ""
echo "============================================"
echo "Radioberry software installation @RPI-5"
echo "============================================"
echo ""
echo ""

fpgatype=2; #default
while true; do
read -p "Install CL016 or CL025 radioberry version: 1 = CL016 or 2 = CL025? " type
case $type in
	[1]* ) fpgatype=1; break;;
	[2]* ) fpgatype=2; break;;
	* ) echo "Please answer 1 or 2 for the FPGA used in your radioberry.";
esac
done

function install_dependency {
	echo "--- Installing dependency: $1"
	sudo apt-get -y install $1
}

sudo apt-get update
install_dependency linux-headers-$(uname -r)
install_dependency linux-headers-rpi-2712
install_dependency build-essential
install_dependency git
install_dependency device-tree-compiler

if [ ! -d "/lib/modules/$KERNEL_RELEASE/build" ]; then
	echo ""
	echo "No kernel headers found for the running kernel $KERNEL_RELEASE."
	echo "If the kernel was just updated, reboot first and run this script again."
	exit 1
fi

if [ -d "Radioberry-2.x" ]; then
    DO_CLEANUP=false
else
    DO_CLEANUP=true
	git clone  --depth=1 https://github.com/pa3gsb/Radioberry-2.x
fi

RB_RPI5="$(pwd)/Radioberry-2.x/SBC/rpi-5"

function cleanup {
	cd "$RB_RPI5/../../.."
	if [ "$DO_CLEANUP" = true ]; then
		echo "Cleaning up..."
		sudo rm -rf Radioberry-2.x
	fi
}

DRIVER_VERSION=$(grep -m1 '#define VERSION ' "$RB_RPI5/device_driver/pio-mode/driver/rb2-rp1-pio.c" | cut -d '"' -f2)
FIRMWARE_VERSION=$(grep -m1 '#define FIRMWAREVERSION' "$RB_RPI5/device_driver/firmware/radioberry.h" | cut -d '"' -f2)

echo ""
echo "You will install the following versions: "
echo ""
echo "	Driver version   $DRIVER_VERSION (RP1-PIO)"
echo "	Firmware version $FIRMWARE_VERSION"
echo ""

sudo systemctl stop radioberry
sudo systemctl disable radioberry

#-----------------------------------------------------------------------------
# The gateware must be in /lib/firmware before the driver is loaded; the
# driver loads radioberry.rbf into the FPGA when it binds.

if [[ $fpgatype == 1 ]]; then
	echo "Installing Radioberry gateware Cyclone 10 CL016..."
	sudo cp "$RB_RPI5/releases/dev/CL016/radioberry.rbf" /lib/firmware
	echo ""
	echo "Radioberry gateware Cyclone 10 CL016 installed."
fi

if [[ $fpgatype == 2 ]]; then
	echo "Installing Radioberry gateware Cyclone 10 CL025..."
	sudo cp "$RB_RPI5/releases/dev/CL025/radioberry.rbf" /lib/firmware
	echo ""
	echo "Radioberry gateware Cyclone 10 CL025 installed."
fi

#-----------------------------------------------------------------------------
echo "Installing Radioberry driver..."

#unregister radioberry driver
sudo modprobe -r radioberry

# new raspios uses /boot/firmware instead of /boot
if [ -d "/boot/firmware" ]; then
    BOOT_PATH="/boot/firmware"
else
    BOOT_PATH="/boot"
fi

if [ ! -d "/lib/modules/$(uname -r)/kernel/drivers/sdr" ]; then
	sudo mkdir -p /lib/modules/$(uname -r)/kernel/drivers/sdr
fi

NEED_REBOOT=false

cd "$RB_RPI5/device_driver/pio-mode/driver"
make clean
make
if [ $? -eq 0 ]; then
	sudo cp radioberry.ko /lib/modules/$(uname -r)/kernel/drivers/sdr
	sudo cp include/radioberry_ioctl.h /usr/local/include

	sudo cp radioberry.dtbo "$BOOT_PATH/overlays"
	#add driver to config.txt
	sudo grep -Fxq "dtoverlay=radioberry" "$BOOT_PATH/config.txt" || sudo sed -i '$ a dtoverlay=radioberry' "$BOOT_PATH/config.txt"

	sudo depmod

	# The overlay becomes active at boot. When it is already active (re-install)
	# the new driver can be loaded right away; otherwise a reboot is needed.
	if [ -d "/proc/device-tree/radioberry" ]; then
		sudo modprobe rp1_pio
		sudo modprobe radioberry
		sudo chmod 666 /dev/radioberry
	else
		NEED_REBOOT=true
	fi
	#show radioberry driver info.
	sudo modinfo radioberry

	echo ""
	echo "Radioberry driver installed."
else
    echo "Radioberry driver installation failed."
    echo ""
	echo "You are using a linux version without linux header files; choose an other distro."
	cleanup
	exit 1
fi

#-----------------------------------------------------------------------------
echo "Installing Radioberry firmware..."

cd "$RB_RPI5/device_driver/firmware"
sudo make clean
sudo make
if [ $? -eq 0 ]; then
	sudo cp radioberry  /usr/local/bin
	sudo chmod +x /usr/local/bin/radioberry

	echo ""
	echo "Radioberry firmware installed."
else
    echo "Radioberry firmware installation failed."
    echo ""
	echo "Looking into the log and try to find out what is wrong."
	cleanup
	exit 1
fi

#-----------------------------------------------------------------------------
echo "Installing radioberry service ..."

cd "$RB_RPI5/device_driver/systemd"

sudo cp radioberry.service /etc/systemd/system/radioberry.service
sudo cp radioberryd /etc/init.d/radioberryd
# Strip Windows line endings (CRLF); a "#!/bin/sh\r" shebang fails with error 2.
sudo sed -i 's/\r$//' /etc/systemd/system/radioberry.service /etc/init.d/radioberryd
sudo chmod +x /etc/init.d/radioberryd
sudo systemctl daemon-reload

echo "Radioberry service installed."

#-----------------------------------------------------------------------------
cleanup

sudo systemctl enable radioberry
if [ "$NEED_REBOOT" = false ]; then
	sudo systemctl start radioberry
fi

echo ""
echo ""
echo "============================================"
echo "Radioberry software is installed!"
if [ "$NEED_REBOOT" = true ]; then
echo ""
echo "Please reboot the Raspberry Pi 5 to activate"
echo "the radioberry device tree overlay:"
echo "	sudo reboot"
fi
echo ""
echo "Have fun using the SDR Radioberry"
echo ""
echo "73 Johan PA3GSB"
echo "============================================"
echo ""
echo ""

exit 0
