# Calibration

You need one sheet of ordinary printer paper and a clean, cold nozzle. The screen
heats the bed by itself, because a warm bed has a slightly different height.

Do the steps in this order.

## 1. Nozzle height (required)

**Calibrate > Nozzle height > Start**

The nozzle stops well above the middle of the bed. Bring it down:

1. Use the **1** mm button while there is clearly room.
2. When the gap is about as thick as a coin, change to **0.1**.
3. Slide the paper under the nozzle and use **0.01** until the paper just drags.
4. **Save.** Klipper restarts.

It is normal that the number goes below zero, for example to -3.3: until now
Klipper did not know where your bed is.

Printing is blocked until this is done.

If the down buttons turn grey before the paper drags, your bed is further away than
this configuration allows. Press **Cancel** and please open an issue.

## 2. Bed mesh (recommended)

**Calibrate > Bed mesh > Measure all 9**

The same paper test at nine points. Later you can tap a single point to check only
that one.

## 3. Z offset (fine tuning)

**Calibrate > Z offset**, or the arrows on the print screen during a first layer.
Save it when the first layer looks right.

## Glass, PEI or another build plate

A different plate changes the distance between the nozzle and the bed. Our own
printer has glass in place of the stock plate, and its bed is about 0.7 mm lower.

- **Do step 1 again every time you change the type of plate.** Saving clears the
  old bed mesh, so measure that again too.
- Never copy height values from another printer or from the internet.
- Glass **in place of** the stock plate is what we use. If you put a plate **on top
  of** the stock one, the bed is higher than before. Always run step 1 before
  anything else moves the nozzle down.

## Temperatures

The nozzle settings in `printer.cfg` were measured on our printer and are a good
start. To measure your own, in the Fluidd or Mainsail console:

```
M106 S255
PID_CALIBRATE HEATER=extruder TARGET=220
SAVE_CONFIG
```

The 0.4 mm nozzle is rated for 265 °C. The screen shows higher targets in red, and
Klipper stops everything at 280 °C.
