# FAQ

## "Failed to open /dev/gpiochip0: Permission denied"

The user that runs the driver is not in the **gpio** group:

```bash
sudo usermod -aG gpio vscp
```

Then restart the daemon (or log in again).

## "Failed to request GPIO 18 as output: Device or resource busy"

Another program, or a kernel driver, has the line. `gpioinfo` shows who uses it. Common reasons: an overlay (PWM, SPI, I2C, 1-Wire, UART) uses the pin, or another program (an old pigpiod, a Python script) holds it.

## Which GPIO chip is used on a Raspberry Pi 5?

The header is on the RP1 chip, *pinctrl-rp1*. Its number changed between kernels (gpiochip4 on early kernels, gpiochip0 later), so use `"chip" : "auto"`, which finds it by its label.

## Does the driver need pigpio, wiringPi or libgpiod?

No. It uses the kernel's GPIO character device and PWM sysfs interface directly. pigpio and wiringPi do not work on the Pi 5 and on 64-bit kernels without help; this driver does.

## The input sends many events for one press

Raise `debounce` (try 30-50 ms for a mechanical button).

## Can the driver read a counter, a 1-Wire sensor or I2C?

No, only plain inputs, outputs and PWM. See the other VSCP drivers, such as vscpl2drv-wire1.

## Does it work on other computers than the Raspberry Pi?

Yes, on any Linux computer with a GPIO chip (kernel 5.10 or later): name the chip with `chip`. Also a USB GPIO adapter that the kernel knows, such as an FTDI or CP2104 with GPIO, shows up as a gpiochip.

## Where do I find the VSCP level II driver API specification?

[Here](https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_driver_interfaces).

## Which license is used?

The driver code is released under the MIT license. The documentation is licensed under Creative Commons BY 4.0.

[filename](./bottom-copyright.md ':include')
