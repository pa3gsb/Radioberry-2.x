## Radioberry software installation script @RPI-5

This is a development release of the Radioberry software for the Raspberry Pi 5.

The script installs the whole Radioberry software stack for the Pi 5:

- the gateware (CL016 or CL025),
- the kernel driver (RP1-PIO mode) and the device tree overlay,
- the firmware,
- the radioberry service.

https://github.com/pa3gsb/Radioberry-2.x/wiki/Radioberry-Software-stack

Requirements:

- Raspberry Pi 5 with 64-bit Raspberry Pi OS,
- Linux kernel 6.18.60+rpt-rpi-2712 or newer (check with: uname -r).

The script checks this and stops on an older kernel. Update first with:

    sudo apt update && sudo apt full-upgrade && sudo reboot

Installation is easy:

Open a command window and execute the following commands:


cd /tmp
wget https://raw.githubusercontent.com/pa3gsb/Radioberry-2.x/master/SBC/rpi-5/releases/dev/radioberry_install.sh
sudo chmod +x radioberry_install.sh
./radioberry_install.sh


After the first installation, reboot the Pi to activate the radioberry
device tree overlay; the script tells you when this is needed.

Check the installation:

    sudo modinfo radioberry
    ls -l /dev/radioberry
    sudo systemctl status radioberry
