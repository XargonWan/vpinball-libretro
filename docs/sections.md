# Displays ("sections") of a table

A VPX table has up to four displays: the **playfield**, the **backglass**, the **score view** (the DMD or the segment displays) and the
**topper**. Libretro has one picture per core, so the core can put all of them in that one frame.

Core option `vpinball_sections` (restart the content to apply):

- `playfield` (default): the frame is the playfield alone, `vpinball_view_size` wide and high. What any frontend wants.
- `all`: the frame carries the four displays one under the other. Every region is as wide as the playfield (W) and its height follows from W
  alone, so a frontend finds the regions from the frame's size:

| region     | y starts at      | size       |
|------------|------------------|------------|
| playfield  | 0                | W x H      |
| backglass  | H                | W x 3W/4   |
| score view | H + 3W/4         | W x W/4    |
| topper     | H + 3W/4 + W/4   | W x W/4    |

The frame is W x (H + 5W/4) (540 x 1635 for the default 540 x 960), so H = frame height - 5W/4. A display is fitted whole in its region,
centred, black around it; a display the table does not use is black.

How it is made (patch 0012): `VPinballSetAncillaryCapture(window, w, h)` before `VPinballPlay` turns the backglass, score view and topper
into offscreen outputs (the mode VPX's own media capture uses), and `VPinballCaptureFrames(mask, cb, user)` reads them back with the playfield.
An engine without these two functions gives the playfield alone.

## What is verified

- The frame has the size above, the playfield is in its region, and the backglass output delivers its frames (about one per playfield frame).
- NOT verified: that a display has content. The test tables (Zelda, Alien, Spider-Man) have no backglass (`.directb2s`), and their score view
  gives no frame in capture mode, so every ancillary region is black there. A table with a `.directb2s`, or a DMD drawn by a plugin into the
  score view, is needed to see them.
- The score view and the topper have delivered no frame so far.
