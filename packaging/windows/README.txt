DeckTX for Windows - airplane build (version 16)
================================================

This is the same airplane build of DeckTX you run on the Steam Deck (version 16),
ported to Windows 10 and 11 (64-bit). It flies the plane with a game controller
through your ELRS TX module, and shows FPV video from a USB video receiver or
capture card.

What's new in version 16
------------------------
  A first-flight setup guide with a failsafe test, a laptop battery warning, a hand
  launch that hands the throttle back by itself (and can add up elevator), touch
  scrolling, and fixes. See "Version 16" below.
  Version 15 added the flying helpers: D-pad trims, a hand-launch helper, a pre-flight
  checklist, spoken and rumble alerts (battery, signal, video), a flight timer and
  logbook, and FPV video recording. See "Flying helpers" below.
  Version 14 made every control movable to another button or stick, and added a
  low-rates switch on LS/L3 (left stick click).
  Version 13 added stick sensitivity settings: rate, expo, reverse, throttle limit,
  dead zone and presets.
  Version 12 added a mini map in the corner of the FPV view.
  Version 11 added the live map, with maps you can save at home for a field with no
  internet, and flight instruments (horizon, heading, speed and height) on the FPV view.

Starting it
-----------
  1. Keep all the files in this folder together, then double-click DeckTX.exe.
     Nothing needs installing.
  2. If Windows says "Windows protected your PC", click "More info" and then
     "Run anyway". The app isn't code-signed, so Windows doesn't recognise it.
  3. For full screen: right-click DeckTX.exe > Create shortcut (on Windows 11 it's
     under "Show more options"). Right-click the shortcut > Properties, and add
     --fullscreen  to the end of
     "Target" (after the closing quote, with a space before it). Full screen adds
     an Exit button.

Game controller
---------------
  Plug in or pair an Xbox, PlayStation or Switch Pro controller before or after
  starting the app, then pick it in the "Gamepad" list.
  If Steam is open, its desktop controller settings can turn the controller into a
  mouse. If the sticks move the mouse pointer, close Steam while flying.

  The usual buttons (see "Control mapping" below to change them):

  Xbox button       PlayStation      Does
  ---------------   --------------   -----------------------------------------
  Right stick L/R   Right stick L/R  CH1 Roll (ailerons)
  Right stick U/D   Right stick U/D  CH2 Pitch (elevator)
  RT                R2               CH3 Throttle (only when armed)
  Left stick L/R    Left stick L/R   CH4 Yaw (rudder)
  LB                L1               Arm/disarm the throttle (also CH5)
  RB                R1               CH6 toggle
  Menu              Options          CH7 toggle
  View              Share/Create     CH8 toggle
  Y                 Triangle         FPV video view on/off (not sent to the plane)
  X                 Square           Controls overlay on/off in the FPV view (not sent)
  B                 Circle           Map on/off (not sent to the plane)
  LS (click)        L3               Low rates on/off (not sent to the plane)
  D-pad             D-pad            Trims: left/right roll, down nose up, up nose down
  A                 Cross            Hand launch, when armed (see Flying helpers)

  The throttle stays at minimum until you press LB/L1 to arm it. Connecting or
  disconnecting always disarms it. With no TX module connected you're in preview
  mode: the bars move so you can check the controller, but nothing is sent.

TX module (RadioMaster Ranger Nano)
-----------------------------------
  Set the module up exactly as for the Steam Deck (the one-time hardware.html pin
  change, and power from the XT30 battery lead). A module already set up for the
  Deck works on the PC as it is.

  1. Power the module and plug its USB-C into the PC.
  2. It appears in "Serial Port" as a COM port (for example COM3).
     If no COM port appears, Windows is missing the USB driver: install the
     "CP210x USB to UART Bridge VCP driver" from Silicon Labs (silabs.com), or the
     CH340 driver if your module or adapter uses that chip, then plug it in again.
  3. Leave the baud rate at 921600 and click Connect.
  4. While connected, the controller only flies the plane: it can't click buttons
     in the app. Use the mouse for the app.

FPV video
---------
  Plug in the USB video receiver or capture card and press Y (or click "Start FPV
  view"). A webcam also works for testing. The top-left corner shows SAFE/ARMED
  with throttle %, link quality, and the plane's battery voltage.

  The bottom-left corner shows your controls like a radio's two sticks: the left
  box is rudder (left/right) and throttle (up/down, from RT), the right box is
  roll and pitch. The throttle dot is red when armed and green when safe, and
  Aux 2-4 light up when their switches are on. It shows what is actually sent to
  the plane. Press X (or click "Hide controls") to hide or show it.

  If no video device shows up:
    - Windows Settings > Privacy & security > Camera: turn on "Camera access" and
      "Let desktop apps access your camera".
    - Only one app can use a camera at a time. Close the Camera app, Teams, Zoom,
      OBS or Discord.

Version 16
----------
  First-flight setup guide
    A step-by-step screen for getting a new plane ready, with live checks: controller,
    TX module, binding the receiver, which way each control surface moves, a failsafe
    test, and the motor and battery. Open it from the "First flight?" card on the main
    screen (it stays until you finish the guide or tap "Not now"), or with "Setup guide"
    in Flight settings.
    The failsafe test, with the propeller OFF: arm, run the motor slowly with R2 and
    press "Start the test". DeckTX stops sending for 5 seconds, like flying out of
    range. The receiver must stop the motor by itself; the guide shows the link drop and
    come back. If the motor keeps running, the guide says how to set the receiver's
    failsafe.

  Laptop battery warning
    On a laptop or handheld PC, its own charge shows in the top bar ("PC 64%", amber
    when low, red when critical) and in the Flight card with the time left. It says
    "Computer battery low" at 20%, and "Computer battery critical, land the plane" at
    10% and every minute after while connected, with a rumble. Both levels are in Flight
    settings, under Battery warnings. Plugging in the charger clears them. On a desktop
    PC with no battery, nothing shows.

  Better hand launch
    The launch throttle is now held for 5 seconds ("Hold for" in Flight settings, 2
    to 15). If you haven't taken over with R2 by then, it says "take the throttle" and
    eases off to wherever R2 is over 3 seconds, so you're never stuck at launch
    throttle.
    There's also an optional up elevator ("Up elevator", off to start; 5-10% suits most
    planes): added from the spin-up, it fades out over a second once you take over.

  Touch scrolling
    Drag a finger up or down on any screen to scroll it, like on a phone, and flick it
    to keep it going. A drag that starts on a button doesn't press it, and one that
    starts on a slider leaves the slider where it was. A plain tap works as before.

  Fixes
    - Arming and using the throttle in preview mode no longer counts as a flight in the
      logbook, or sets off the flight-time callouts.
    - Each flight's spreadsheet (CSV) is saved to disk every second while flying, so a
      crash or a flat battery doesn't lose the end of it.
    - If the PC sleeps or DeckTX stops for more than 10 seconds while armed, it
      comes back disarmed ("disarmed after a pause") instead of with the motor live.
    - Stopping a video recording no longer holds up the controls while the file is
      finished: it's saved in the background.
    - "Rec" is greyed out when no video receiver is plugged in.
    - Closing DeckTX no longer crashes on the way out (a sound clean-up bug from
      version 15).
    - A flag shared between the TX module's threads is now thread-safe.

Flying helpers (version 15)
---------------------------
  Trims
    The D-pad trims the plane, like the trim switches on a radio: left and right trim
    roll, down trims the nose up, up trims it down. Each press is one small step; hold
    it to keep going. A beep and a tick on the controller (if it has rumble motors) confirm each step, and a double beep
    means it's back in the middle. The D-pad trims while connected, or in the FPV view
    (in preview mode it moves around the screen instead). The Controls card shows the
    trims, with arrows to change them by touch and "Center all". They're kept between
    runs. Rudder trim has no button to start with: give it one in Control mapping.
    On a first flight, trim until the plane flies straight with the sticks let go.

  Hand launch
    Throwing a plane takes a hand. Arm with LB/L1, hold the plane, then press A (Cross on PlayStation): DeckTX
    counts "three, two, one", spins the motor up to the launch throttle (75% to start)
    and holds it there while you throw. Then pull RT/R2 past that throttle to take over
    ("your throttle"). Press A (Cross on PlayStation) again to stop at any time, or disarm. The launch
    throttle and countdown are in Flight settings. Try it with the propeller off first.

  Pre-flight checklist
    The Pre-flight checklist card checks what DeckTX can see (controller, TX module,
    receiver link, the plane's battery voltage, the FPV picture) and lists the rest to
    tick by hand: propeller and parts tight, battery and balance, control surfaces,
    failsafe, field clear. While connected, arming waits until it's done or you tap
    "Skip this time" (pressing LB/L1 too early says "checklist first"). After the first arm,
    arming works freely until the battery is changed, so a disarm in the air can always
    be undone. The requirement can be turned off in Flight settings.

  Spoken alerts and rumble
    DeckTX talks through the PC's speakers and buzzes the controller (if it has rumble motors):
      - "Armed", "Disarmed", "Low rates", "High rates", and the battery's cell count.
      - "Battery low" and "Battery critical, land now" (3.5 V and 3.3 V per cell under
        load to start). This needs the receiver to send the flight battery's voltage:
        on an ER6, solder its voltage wire (EXT-V) to the ESC's battery wires. Without
        it the ER6 only reports its own 5 V, and DeckTX says so instead of warning.
      - "Signal weak" (link quality under 50%), "Signal lost", "Signal restored".
      - "Video lost" and "Video back", while armed in the FPV view or recording.
      - "Controller disconnected" (nothing reaches the plane, so it goes to failsafe)
        and "Transmitter disconnected".
    Voice, beeps, rumble and volume are in Flight settings, with a Test button.

  Flight timer and log
    The timer counts while the throttle is armed: in the Flight card, the top bar and
    the FPV view. It says the flight time every minute, "one minute left", and "time to
    land" at the limit (6 minutes to start: time a full battery on the ground, and set
    it a little shorter). A flight ends 30 seconds after disarming. Flights with real
    throttle go in the Flight log card: when, time in the air, the battery voltage
    before and at its lowest, and the worst link quality. Each flight's controls and
    telemetry are also saved ten times a second as a spreadsheet (CSV) file in
    %APPDATA%\DeckTX\DeckTX\flights.

  Video recording
    The FPV video is recorded as an MP4 file while armed (and for 5 seconds after), like
    the recorder in FPV goggles, into your Videos folder, in DeckTX. Record by hand with "Rec" in the FPV
    view or "Record video" in the Flight log card. Recording stops by itself if the disk
    is nearly full, and a recording cut short by a crash or a flat battery still plays.
    Automatic recording can be turned off in Flight settings.

  Flight settings: tap "Flight settings" in the Flight card. B or "Done" goes back.

Control mapping and low rates (version 14)
------------------------------------------
  Every control can go on a different button or stick. Click "Control mapping" in the
  Controls card, click a control, then press the button or move the stick you want for it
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

  Low rates: press LS/L3 (the left stick, pushed in) to switch to low rates, and again to
  switch back. While on, roll, pitch and yaw use the low rate and expo set in Stick
  sensitivity (50% and 30% to start), and "LOW RATES" shows at the top of the screen and
  in the FPV view. Handy for a calm first flight, or to settle the plane in wind.

Stick sensitivity (version 13)
------------------------------
  Click "Stick sensitivity" in the Controls card to set how strongly the sticks move the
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
  the throttle is armed: disarm with LB/L1 first. "Reset to defaults" puts everything
  back. B (Circle) or "Done" goes back.

Map (version 11)
----------------
  Press B (Circle on PlayStation), or click "Map", to see where the plane is on a map.
  Press it again, or click "Exit map", to go back. The controls keep being sent the
  whole time, and B isn't sent to the plane.
    - The plane is the white arrow, pointing the way it's flying (amber when its GPS
      signal is lost). Its path since you armed it is drawn behind it in blue.
    - The green house is home. The circles around it show the distance from home.
    - Drag to move the map. Zoom with - and +, or use the mouse wheel or double-click.
    - "Follow plane" keeps the plane in the middle. "Home" jumps back to home.
    - "Go to" moves the map to coordinates you type or paste, like 38.2098, -84.5588.
      In Google Maps, right-click a spot (or long-press it on a phone) to get them.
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
  Click it to open the full map. Hide or show it with the "Mini map" button in the FPV
  view, or "Mini map on video" in the FPV video card. It uses the same saved maps and
  layer (Satellite, Topo or Radar) as the full map, so save your field first.

Updates (version 9)
-------------------
  This is the last version you install by hand.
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
      phone's camera can scan to open the map there. It's saved on this PC, so it's
      still there if DeckTX closes or crashes, or the battery dies.

  Setting up INAV to work with DeckTX (INAV Configurator, on a PC):
    1. Ports: set the UART wired to the ER6's CRSF port to "Serial RX", and turn on GPS
       on the UART the GPS is wired to. Receiver tab: type Serial, provider CRSF.
    2. Check the Receiver tab bars move the right way with DeckTX connected.
    3. Modes: DeckTX's switches send about 1000 when off and 1500 when on, so use the
       range 1300-2100 for each:
         ARM               Aux 1  (LB / L1)
         ANGLE             Aux 2  (RB / R1)
         NAV RTH           Aux 3  (Menu / Options)
         NAV CRUISE        Aux 4  (View / Share)
       Release the trigger before arming: INAV won't arm with the throttle up.
    4. Failsafe: set it to RTH (return to home).
    5. ELRS sends the GPS back on its own. Leave "Telem Ratio" in the module's settings at
       Std; if GPS updates are slow, try 1:16 or 1:8.
    6. Propeller off: arm, switch to ANGLE, tilt the plane by hand and check every
       control surface moves to level it, not the wrong way. Do this before every first
       flight after a change.
  Fly the first flights in ANGLE close by. Test RTH high up and nearby before trusting
  it. Keep the plane where you can see it: the FAA requires it, autopilot or not.

Before flying
-------------
  - Stop the PC from going to sleep, and keep a laptop plugged in. If the PC
    sleeps, the plane loses its signal.
  - Set the receiver failsafe so the throttle goes to minimum on signal loss.
  - Bench-test with the propeller removed.

License and source
------------------
DeckTX is free software under the GNU GPL v3 (see LICENSE). Original source:
  https://github.com/PixelyIon/DeckTX
The exact changes made for this build are in decktx-airplane.patch. Apply it to
commit efa02a6, or get the full source with history from
https://github.com/footmeat/DeckTX-airplane. Libraries included in the app and their licenses:
THIRD-PARTY-NOTICES.txt. To build for Windows from Linux with MinGW-w64:
  cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-toolchain.cmake -DCMAKE_BUILD_TYPE=Release
  ninja -C build-win
