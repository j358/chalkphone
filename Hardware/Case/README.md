# Phone case

The 3D‑printed case: two parts, as binary STL from the design's revision PhoneBody8 (Pro/DESKTOP 8). The source design file isn't in the repo.

| File | Part |
|---|---|
| `case-bottom.stl` | The base: 185 × 61 mm, with a round cradle at each end for the handset |
| `case-top.stl` | The top plate: 123 × 61 mm, with the keypad window and the LED hole |

Both parts share one coordinate system, in millimetres with z up, so they load already assembled. The long edge with the ports is at x = −61.

Measured from the meshes:

- **Port opening**, on the long edge at x = −61: a notch 21 mm wide and 3.5 mm tall in the top part, above a 28 × 2 mm slot in the bottom part, which is where the board's edge sits. It holds the board's two USB‑C sockets. Seen facing that edge, the **left** socket is for the **handset** and the **right** one is for **power and setup**.
- **Keypad window**: 46 × 57 mm, with a 0.5 mm chamfer and a wider recess below for the 3×4 keypad module.
- **LED hole**: 6.4 mm across, below the `*` key, for a light pipe over the board's RGB LED.

The Help page's drawings (`Source/Frontend/src/assets/help/`) are rendered from these meshes. The USB‑C sockets, keypad and light pipe are drawn in approximately, because they aren't in the meshes.
