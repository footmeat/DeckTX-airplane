DeckTX - airplane throttle build, version 14
============================================

This is DeckTX by Mark Collins (PixelyIon), based on its release v6 (commit efa02a6),
built for the Steam Deck with changes for fixed-wing planes:

  Stock DeckTX puts throttle on BOTH triggers combined, so with no trigger pressed the
  throttle sits at 50%. That is fine for some drones but dangerous for an airplane ESC.

  In this build:
    - Throttle uses the RIGHT TRIGGER (R2) only. Released = motor off, full pull = full power
      (or the throttle limit, if you set one under Stick sensitivity).
    - Throttle is held at minimum until you ARM it by pressing L1 (toggle). Press L1 again
      to disarm. The screen shows "THROTTLE SAFE" (green) or "THROTTLE ARMED" (red).

  Version 2 also fixes a freeze ("not responding"):
    - Only USB devices (ttyUSB / ttyACM) are listed. Stock DeckTX also listed the Deck's
      built-in ttyS ports, and connecting to one could hang the app.
    - With no TX module plugged in, the app says so instead of offering a dead port.
    - A clear message if the serial-port permission is missing.

  Version 3 adds:
    - PREVIEW MODE: when no TX module is connected, the control bars still show and move,
      so you can check your sticks, triggers and arming without any hardware. Nothing is
      sent while previewing.
    - Connecting or disconnecting always disarms the throttle.
    - While connected, the gamepad only flies the plane: it can no longer move focus around
      the app or press buttons like Disconnect by accident. Use the touchscreen for the UI.

  Version 4 adds FPV video:
    - Plug a UVC video receiver or a capture card (analog receiver -> RCA -> USB) into the
      Deck's hub, then press Y (or tap "Start FPV view"). The video fills the screen.
    - The corner overlay shows SAFE/ARMED with throttle %, link quality, and the plane's
      battery voltage (if the receiver's voltage wire is connected).
    - The controls keep being sent in every view; switching views never interrupts them.
    - If there's no picture, the screen says why (no receiver found, no signal, unplugged).
    - Press Y again (or tap "Exit FPV view") to get back to the control panel.

  Version 5 fixes choppy video on capture cards:
    - DeckTX now picks the video mode itself: the smoothest frame rate (25+ fps), at the
      size closest to analog FPV video (720x480). Before, it took the largest mode, which
      on USB 2.0 capture cards is often 1080p at only 5 fps.
    - The control panel shows the mode in use, e.g. "Video mode: 720x480 at 30 fps".
    - Devices that only send compressed MJPEG video aren't supported yet; the app says so.

  Version 6 also builds for Windows (a separate download). On the Deck nothing changes,
  except that if DeckTX can't start, it now shows the reason in a message box.

  Version 7 adds a controls overlay to the FPV view:
    - Two boxes in the bottom-left corner show your sticks like a radio's: the left box is
      rudder (left/right) and throttle (up/down, from R2), the right box is roll and pitch.
      The throttle dot is red when armed and green when safe.
    - Aux 2-4 light up underneath when their switches are on.
    - It shows what is actually sent to the plane, so a disarmed throttle shows zero.
    - Press X (or tap "Hide controls") to hide or show it. X isn't sent to the plane.

  Version 8 adds the plane's GPS location and flight mode (see below).

  Version 9 updates itself (see below), so this is the last version to install by hand.

  Version 10 has a new look: a modern font with icons, rounded cards in two columns
  (one on narrow windows), a status bar across the top (armed or safe, connected,
  link, battery, flight mode, version), live stick and channel displays, and cleaner
  see-through panels on the FPV screen. When the plane's GPS signal is lost, its last
  known location and QR code move to the top.

  Version 11 adds a live map with offline maps for the field, and flight instruments on the
  FPV view (see below).
  Version 12 adds a mini map to the FPV view.
  Version 13 adds stick sensitivity settings: rate, expo, reverse, throttle limit and
  dead zone, with presets.
  Version 14 makes every control mappable to another button or stick, and adds low
  rates on L3.

Controls (Mode 2, the usual buttons; see Control mapping to change them)
-----------------------------------------------------------------------
  Right stick left/right  -> CH1  Roll (ailerons)
  Right stick up/down     -> CH2  Pitch (elevator)
  R2 (right trigger)      -> CH3  Throttle (only when armed)
  Left stick left/right   -> CH4  Yaw (rudder)
  L1                      -> arm/disarm throttle (also toggles CH5)
  R1                      -> CH6 toggle
  Menu (start)            -> CH7 toggle
  View (back)             -> CH8 toggle
  Y                       -> FPV video view on/off (not sent to the plane)
  X                       -> controls overlay on/off in the FPV view (not sent to the plane)
  B                       -> map on/off (not sent to the plane)
  L3 (left stick click)   -> low rates on/off (not sent to the plane)

Control mapping and low rates (version 14)
------------------------------------------
  Every control can go on a different button or stick. Tap "Control mapping" in the
  Controls card, tap a control, then press the button or move the stick you want for it
  (for a stick, move it the way that should give right, up or more throttle). It waits 8
  seconds, and pressing it to assign it doesn't switch anything.
    - Each button or stick does one thing: taking one for a control frees it from the
      control that had it, and the screen says which. Any control can also be left with
      nothing, with the X beside it.
    - Stick layout: Mode 2 (roll and pitch on the right stick, the default) or Mode 1
      (pitch and yaw on the left stick, roll on the right).
    - The throttle can be either trigger, or a stick pushed up (let go = motor off).
    - Aux 2-4 and low rates can toggle (press on, press again off) or work only while
      held. Arm always toggles.
    - A stick pushed one way can be a button too, like the left stick pushed up.
    - The app's own buttons (FPV view, controls overlay, map) can move too; the labels
      on screen, like "Map (B)", follow.
    - The "Checks" box warns about anything left without a button, like the throttle.
  Changes are kept between runs, and locked while the throttle is armed. "Reset to
  defaults" puts every control back on its usual button. Check every control on the
  bench, propeller off, after changing them.

  Low rates: press L3 (the left stick, pushed in) to switch to low rates, and again to
  switch back. While on, roll, pitch and yaw use the low rate and expo set in Stick
  sensitivity (50% and 30% to start), and "LOW RATES" shows at the top of the screen and
  in the FPV view. Handy for a calm first flight, or to settle the plane in wind.

Stick sensitivity (version 13)
------------------------------
  Tap "Stick sensitivity" in the Controls card to set how strongly the sticks move the
  plane. Each control has a graph of its response, with a dot showing where your stick is
  right now.
    - Presets: Gentle (60% rate, 40% expo) for first flights, Sport (85%, 25%), and Full
      (100%, no expo), which is how DeckTX has always worked and the default.
    - Rate: how far the control surface moves at full stick. Lower is calmer.
    - Expo: makes small stick movements gentler near the middle, but still reaches the
      rate's full throw at the end of the stick.
    - Reverse: flips a control's direction. If you use it, check on the bench that the
      control surface moves the right way before flying.
    - Throttle: Limit caps the motor at a fully pulled trigger; Expo gives finer control
      at low throttle.
    - Stick dead zone: stick movement this close to the middle is ignored (6% by
      default). Raise it if the controls twitch with the sticks let go.
  Changes are sent to the plane right away and kept between runs. They're locked while
  the throttle is armed: disarm with L1 first. "Reset to defaults" puts everything
  back. B or "Done" goes back.

Map (version 11)
----------------
  Press B, or tap "Map", to see where the plane is on a map. Press B again, or tap
  "Exit map", to go back. The controls keep being sent the whole time, and B isn't
  sent to the plane.
    - The plane is the white arrow, pointing the way it's flying (amber when its GPS
      signal is lost). Its path since you armed it is drawn behind it in blue.
    - The green house is home. The circles around it show the distance from home.
    - Drag to move the map. Zoom with - and +, or double-tap where you want to look closer.
    - "Follow plane" keeps the plane in the middle. "Home" jumps back to home.
    - "Go to" moves the map to coordinates you type or paste, like 38.2098, -84.5588.
      In Google Maps, right-click a spot (or long-press it on a phone) to get them.
      For the Deck's keyboard, press STEAM + X.
    - The layer button switches between Satellite (aerial photos), Topo (roads,
      buildings and contour lines) and Radar (no map: home, the circles and the plane
      on a dark background, so it needs nothing saved).

  Using the map at a field with no internet:
    The map pictures download from the internet (the USGS National Map: free, public
    domain, United States only), so save your field before you go:
      1. At home, with internet, open the map and put your flying field in the middle
         ("Go to", or drag and zoom).
      2. Press "Save area". It saves about a mile (1.5 km) around the middle of the
         map, from the wide view down to close up: about a minute and a few megabytes.
         It saves the layer showing, so do it once on Satellite and once on Topo if you
         want both.
      3. At the field the saved map shows without internet. Anywhere not saved says
         "No saved map here", and Radar always works. The closest zoom levels enlarge
         the most detailed picture, so they look softer.
    With internet, the map also keeps whatever you look at. The Map card in the control
    panel shows how much is saved, with "Delete saved maps".

Flight instruments (version 11)
-------------------------------
  With a flight controller that sends its attitude (INAV does, through ELRS), the FPV
  view shows instruments over the video, like a real plane's:
    - An artificial horizon in the middle that tilts and moves with the plane, with pitch
      marks every 5 degrees and the bank angle on the arc at the top. The amber symbol is
      your plane.
    - A heading tape across the top, with the compass heading in the box.
    - Speed on the left (mph) and height above home on the right (feet), with the climb
      rate under it. These need the plane's GPS.
  Without attitude data the horizon isn't shown, and the heading comes from the GPS
  while moving. Hide them all with the "Instruments" button in the FPV view, or
  "Flight instruments on video" in the FPV video card.

  Check the horizon once on the bench, propeller off: tilt the plane nose up and the
  horizon line should move down; bank it right and the horizon should tilt left side
  down, like the view from a real cockpit. If either goes the wrong way, flip it under
  "Horizon direction" in the FPV video card. INAV needs no flip; ArduPilot flight
  controllers usually need "Flip pitch".

Mini map (version 12)
---------------------
  The FPV view has a small round map in the bottom right corner: north up, the plane in
  the middle, its path, and home with rings around it (the label says how far apart the
  rings are). It zooms out by itself to keep home in view. Past about 2 miles, home sits
  on the edge of the circle, in the direction of home.
  Tap it to open the full map. Hide or show it with the "Mini map" button in the FPV
  view, or "Mini map on video" in the FPV video card. It uses the same saved maps and
  layer (Satellite, Topo or Radar) as the full map, so save your field first.

Updates (version 9)
-------------------
  DeckTX now updates itself. Each time it opens, it checks
  github.com/footmeat/DeckTX-airplane for a newer version (this needs internet; without
  it, the top line just says it couldn't check). When there is one, the top of the panel
  shows "Update available", a "What's new" list and an "Install update" button.
  It downloads the new version, checks that it matches the published checksum exactly,
  swaps it in and restarts. The plane's saved last known location is kept.
  It never installs while connected to the TX module: disconnect first.
  If anything about a download is wrong, it isn't installed and DeckTX stays as it was.

Plane GPS and autopilot (version 8)
-----------------------------------
  This needs a flight controller with a GPS on the plane, such as a SpeedyBee F405
  Wing running INAV. Without one, nothing changes.

  FPV view, top-right corner:
    - Flight mode: autopilot modes (RETURNING HOME, CRUISE, LOITER, WAYPOINT MISSION)
      in blue, FAILSAFE in red, WAITING FOR GPS in yellow.
    - Home: distance, with a green arrow pointing home from the plane's point of view
      (up = straight ahead).
    - Height above home, red when over the FAA's 400 ft limit. Speed and satellites.
    - If the GPS reports stop: GPS SIGNAL LOST, and where the plane was last seen.

  Control panel, "Plane GPS" at the top:
    - Position, distance and direction from home, height and speed.
    - Home is where the plane was when you armed it on the ground (like INAV does).
      "Set home to the plane's position" resets it.
    - Last known location, with "Open map", "Copy coordinates" and a QR code your
      phone's camera can scan to open the map there. It's saved on the Deck, so it's
      still there if DeckTX closes or crashes, or the battery dies.

  Setting up INAV to work with DeckTX (INAV Configurator, on a PC):
    1. Ports: set the UART wired to the ER6's CRSF port to "Serial RX", and turn on GPS
       on the UART the GPS is wired to. Receiver tab: type Serial, provider CRSF.
    2. Check the Receiver tab bars move the right way with DeckTX connected.
    3. Modes: DeckTX's switches send about 1000 when off and 1500 when on, so use the
       range 1300-2100 for each:
         ARM               Aux 1  (L1)
         ANGLE             Aux 2  (R1)
         NAV RTH           Aux 3  (Menu)
         NAV CRUISE        Aux 4  (View)
       Release the trigger before arming: INAV won't arm with the throttle up.
    4. Failsafe: set it to RTH (return to home).
    5. ELRS sends the GPS back on its own. Leave "Telem Ratio" in the module's settings at
       Std; if GPS updates are slow, try 1:16 or 1:8.
    6. Propeller off: arm, switch to ANGLE, tilt the plane by hand and check every
       control surface moves to level it, not the wrong way. Do this before every first
       flight after a change.
  Fly the first flights in ANGLE close by. Test RTH high up and nearby before trusting
  it. Keep the plane where you can see it: the FAA requires it, autopilot or not.

Connecting
----------
  1. Plug in and power the TX module. Its port (ttyUSB0 or ttyACM0) appears in "Serial Port".
  2. Leave baud rate at 921600 and press Connect.
  3. The module's settings (packet rate, power, Bind, etc.) appear below the channels.

Launch option: --fullscreen (or -f) fills the screen and adds an Exit button.

Safety: always set the receiver failsafe so throttle goes to minimum on signal loss,
and bench-test with the propeller removed.

License and source
------------------
DeckTX is free software under the GNU GPL v3 (see LICENSE). Original source:
  https://github.com/PixelyIon/DeckTX
The exact changes made for this build are in decktx-airplane.patch.
Libraries included in the app and their licenses: THIRD-PARTY-NOTICES.txt.
Apply it to commit efa02a6 to rebuild this version from source, or get the full source with
history from https://github.com/footmeat/DeckTX-airplane
