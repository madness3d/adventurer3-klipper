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

### Check which nozzle you have

Flashforge has nozzles for **240 °C** and for **265 °C**. The stock software has a
setting for it, `0.4-240` or `0.4-265`, under Tools > Setting > Extruder. You can also
read the setting over SSH:

```bash
ssh root@10.10.100.254 cat /opt/finder_rush/select-extruder
```

The touch screen reads the same setting and shows targets above the limit in red. You
can change it on the screen: **More > Nozzle limit**. If the screen finds no setting, it
uses 240 °C.

The limit on the screen is a warning. You can still set a target up to 10 °C above it,
and a print file can ask for any temperature. Only `max_temp` in `printer.cfg` really
stops the heating, and ours is 280 °C, for the 265 °C nozzle. **With a 240 °C nozzle, do
this first:**

1. In `printer.cfg`, under `[extruder]`, change `max_temp: 280` to `max_temp: 255`, and
   restart Klipper. Change it back if you later put in a 265 °C nozzle.
2. Check the nozzle temperature in your slicer's filament settings.

The temperature sensor's table ends at 230 °C, so readings above that are an estimate.
We have printed at up to 205 °C.
