### DeckTX airplane build

This is a fork of [DeckTX](https://github.com/PixelyIon/DeckTX) by Mark Collins, adapted for flying a fixed-wing RC plane from a Steam Deck or a Windows PC through an ExpressLRS TX module:

- **Airplane throttle:** right trigger only, held at zero until armed with L1 / LB.
- **Preview mode:** check the controls with no TX module attached.
- **FPV video** from a USB video receiver or capture card, with a status and controls overlay.
- **Plane GPS** (with an INAV or ArduPilot flight controller): flight mode, distance and arrow home, height with a 400 ft warning, and a saved last known location with a map link and QR code.
- **Live map** of the plane, its path and home, with Satellite and Topo maps (USGS, public domain) saved ahead of time for fields with no internet, plus a Radar mode that needs no map, and a mini map on the FPV video.
- **Flight instruments** on the FPV video: artificial horizon, heading tape, speed and height tapes, climb rate.
- **Stick sensitivity**: rate, expo and reverse per control, throttle limit and expo, stick dead zone, with presets and live response curves.
- **Control mapping**: every control on any button or stick (press to assign), Mode 1/Mode 2 layouts, toggle or hold switches, and a low-rates switch.
- **Flying helpers**: D-pad trims, a hand-launch helper (count down, hold launch throttle for a set time with optional up elevator, then hand back to the trigger), a pre-flight checklist before the first arm, spoken and rumble alerts (battery, signal, video, controller, flight time, and the Steam Deck's own battery), a flight timer with a logbook and per-flight CSV telemetry, and FPV video recording to MP4 (H.264).
- **First-flight setup guide**: connect, bind, check each control's direction, a failsafe test that cuts the signal for 5 seconds, and the motor and battery, with live checks.
- **Touch scrolling** on every screen, with flicks, for the Steam Deck's touchscreen.
- **Windows build** alongside the Steam Deck one.
- **Self-updating:** the app checks the `updates` branch of this repository and installs new versions with one click (verified by size and SHA-256, never while connected to the TX module).

Downloads and the latest version live on the [`updates` branch](https://github.com/footmeat/DeckTX-airplane/tree/updates). User guides: [`packaging/steamdeck/README.txt`](packaging/steamdeck/README.txt) and [`packaging/windows/README.txt`](packaging/windows/README.txt).

Building: `cmake -B build -G Ninja && ninja -C build` (Linux), or with `-DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-toolchain.cmake` for Windows from Linux. Publishing an update: `tools/make_update_manifest.py` (see the comment at its top).

The original project's description follows.

---

### DeckTX

#### Description

A dedicated radio transmitter (TX) is conventionally needed to control drones, but any PC (such as the [Steam Deck](https://store.steampowered.com/steamdeck)) can operate as a TX when connected to a TX module, the component that's responsible for communicating with a drone over radio waves. This is plausible using external TX modules (such as the [BetaFPV SuperG Nano](https://betafpv.com/products/superg-nano-transmitter)) which are sold seperately from the radio transmitter, these often contain a USB port for flashing firmware but can be repurposed for communicating with the module itself.

[ExpressLRS](https://www.expresslrs.org/) is the open-source firmware that most modern TX modules run, these are the target of the project and any device configuration is entirely limited to these devices. The process for connecting the module to a PC involves changing the TX/RX pins to the USB ones if available alongside disabling the backpack since it uses the USB RX/TX pins by default, which needs to be done via changing these values within the ExpressLRS's firmware directly and flashing it or if the TX module supports WiFi then using the `{DEVICE_IP}/hardware.html` page. All approaches are covered in more detail [here](https://github.com/kaack/elrs-joystick-control/blob/2b8031a285bde361b8e9e5339518a4fddbdd51d0/README.md#connecting-to-the-elrs-transmitter).

#### Similar Projects

The core approach is identical to [ELRS Joystick Control](https://github.com/kaack/elrs-joystick-control), the primary difference is that DeckTX is a standalone C++ application that has an integrated UI, any external applications aren't needed to utilize it. On the other hand, ELRS Joystick Control hosts a gRPC server and web-app which needs to be connected to via a browser. Another major difference, is that DeckTX can work directly on a Steam Deck running SteamOS, while ELRS Joystick Control can only work on the Steam Deck when running Windows, at the time of writing.

It should be noted that both approaches have different tradeoffs, a browser-based UI isn't as lightweight or performant as a native application but has far more flexibility in terms of UI design and certain rich components such as maps to display GPS data can be trivially added, while being far more difficult to do on the UI framework used by DeckTX.

#### License

DeckTX is licensed at GPL 3.0 as a whole package, since the vast majority of the ecosystem (ExpressLRS, EdgeTX, etc) uses GPL licenses. Certain files are individually licensed at MIT/MPL 2.0 out of preference for a more open license, this is indicated in the SPDX header.