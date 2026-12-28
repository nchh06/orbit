# Check compact selection after hover

In a disposable Wayland session, launch `./build/rust/orbit --demo-media --motion dynamic --offset-y 0 --no-calendar`. Do not use `--smoke`: it disables manual selection.

1. Move the pointer to the top center of Orbit. Wait for Home to open.
2. Hold Shift and scroll down one step. Keep the pointer still. The clock
   should replace Home without waiting for a pointer leave.
3. Scroll down one more step while holding Shift. Media should appear.
   Release Shift and middle-click. The pin should appear on the card.
4. Move away and back. Home should open again. Middle-click to unpin;
   Orbit should collapse and return to Auto.

These isolated KWin captures show the result of step 2 before the fix
(top) and after it (bottom). The date format depends on the locale.

![Home stayed expanded before the fix; the compact clock now appears immediately](../docs/images/hover-comparison.png)
