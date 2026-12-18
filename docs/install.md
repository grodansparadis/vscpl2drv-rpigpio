# Install the driver

## Install with apt

Released packages (`vscpl2drv-rpigpio`) are served by the signed VSCP apt repository
[apt.vscp.org](https://apt.vscp.org), for Debian and Raspberry Pi OS (bullseye, bookworm and trixie) and Ubuntu (jammy and noble).
Add the repository once:

```bash
curl -fsSL https://apt.vscp.org/vscp-archive-keyring.gpg \
  | sudo tee /usr/share/keyrings/vscp-archive-keyring.gpg >/dev/null
. /etc/os-release
echo "deb [signed-by=/usr/share/keyrings/vscp-archive-keyring.gpg] https://apt.vscp.org/ $VERSION_CODENAME main" \
  | sudo tee /etc/apt/sources.list.d/vscp.list
sudo apt update
```

then install with

```bash
sudo apt install vscpl2drv-rpigpio
```

and `sudo apt upgrade` brings new releases. Not every release is built for
every distribution and architecture: if apt does not find the package or the
newest version, take it from the
[releases page](https://github.com/grodansparadis/vscpl2drv-rpigpio/releases). See the
[VSCP apt repository](https://github.com/grodansparadis/vscp/wiki/VSCP-apt-repository) wiki page for more.

## Debian package

Download the package for your computer from the [releases](https://github.com/grodansparadis/vscpl2drv-rpigpio/releases):

| Computer | Package |
|----------|---------|
| Raspberry Pi with 64-bit Raspberry Pi OS (Pi 3, 4, 5, Zero 2 W) | `vscpl2drv-rpigpio_x.y.z_arm64.deb` |
| Raspberry Pi with 32-bit Raspberry Pi OS | `vscpl2drv-rpigpio_x.y.z_armhf.deb` |
| Other Linux PC (x86-64) | `vscpl2drv-rpigpio_x.y.z_amd64.deb` |

`uname -m` tells which one: `aarch64` is arm64, `armv7l` is armhf, `x86_64` is amd64. The armhf package is built for ARMv7; build from source on a Pi 1 or Pi Zero (ARMv6).

```bash
sudo apt install ./vscpl2drv-rpigpio_x.y.z_arm64.deb
```

The driver is installed to */var/lib/vscp/drivers/level2/libvscpl2drv-rpigpio.so* and a sample configuration file to */usr/local/share/vscpl2drv-rpigpio/rpigpio.json*.

## Requirements

* Linux kernel 5.10 or later (GPIO character device uAPI v2). Raspberry Pi OS bullseye and later have it.
* Read/write access to the GPIO chip. `/dev/gpiochip*` belongs to the group **gpio** on Raspberry Pi OS. The user that runs the driver (the *vscp* user for the VSCP daemon) must be a member of it:

```bash
sudo usermod -aG gpio vscp
```

No root rights are needed.

## The GPIO chip

With `"chip" : "auto"` (the default) the driver finds the chip with the 40-pin header of a Raspberry Pi by its label: *pinctrl-rp1* on a Pi 5, *pinctrl-bcm2711* on a Pi 4 and *pinctrl-bcm2835* on older models. Pin numbers are the GPIO (BCM) numbers, not the header pin numbers: GPIO 17 is header pin 11. On other computers *auto* means `/dev/gpiochip0`; name another chip by number, device or label. `gpiodetect` and `gpioinfo` (package *gpiod*) list the chips and their lines.

## PWM

Hardware PWM goes through `/sys/class/pwm`. On a Raspberry Pi the PWM pins are set up with an overlay in */boot/firmware/config.txt* (*/boot/config.txt* on older systems):

| Overlay | Pins |
|---------|------|
| `dtoverlay=pwm` | One channel: GPIO 18 (pwmchip0, channel 0) |
| `dtoverlay=pwm-2chan` | Two channels: GPIO 18 (channel 0) and GPIO 19 (channel 1) |
| `dtoverlay=pwm-2chan,pin=12,func=4,pin2=13,func2=4` | GPIO 12 and 13 instead |

On a Pi 5 the channels are on the RP1 chip, usually *pwmchip2* (`ls /sys/class/pwm`). Raspberry Pi OS gives the **gpio** group access to the PWM files. A pin used for PWM cannot also be an input or output in the driver.

## Use with the VSCP daemon

Add the driver to the daemon's configuration file (*/etc/vscp/vscpd.json*), see [Configure the driver](./configure.md), and put the driver's own configuration file in */etc/vscp/* (for example */etc/vscp/rpigpio.json*). Restart the daemon:

```bash
sudo systemctl restart vscpd
```

## Build from source

See [Build the driver from source](./build.md).

[filename](./bottom-copyright.md ':include')
