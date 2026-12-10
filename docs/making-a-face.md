# Making a watch face

A watch face is **one JSON file**: a name, a palette, and a list of elements placed in pixels on
the 410 × 502 screen. No C, no rebuild of your own code: the firmware's face engine
(`components/face_engine`) draws whatever the file describes.

```
faces/workshop.json ──▶ tools/render_faces.sh ──▶ docs/faces/workshop-day.png   (look at it on the PC)
                   └──▶ built into the firmware ──▶ Settings → Watch face        (wear it)
```

The built-in faces are good starting points: `faces/workshop.json` (PlonkWorks: big stacked
digits), `faces/dial.json` (analog hands and a battery ring) and `faces/neon.json` (PlonkLab neon).

## The loop

1. Copy a face in `faces/` and give it a new `"name"`.
2. `tools/render_faces.sh faces/mine.json` draws it into `docs/faces/mine-<scene>.png`, once per
   scene: `day`, `night` (24-hour, 3 unread), `low` (8 % battery, no phone), `charging`, and
   `unset` (clock never set). The first run compiles LVGL and takes a minute.
3. Open the PNGs. They are the watch's own pixels: the preview compiles the same engine and
   the same fonts as the firmware. The glass's rounded corners are blacked out, as on the wrist.
4. A mistake in the file stops the script with the reason, for example
   `element 4 (text): unknown token "{minit}"`. Nothing is guessed, and a broken face never loads.

To put a face on the watch today it has to be built in: add the file to `faces/`, then one line
in each of `apps/CMakeLists.txt` (`EMBED_TXTFILES`) and `apps/watchface/face_store.c` (an
`EMBEDDED()` line and a row in `FACES`), and flash. Loading faces from the watch's storage
without reflashing is the next step and is not built yet.

## The file

```json
{
  "format": 1,
  "name": "Mine",
  "background": "#000000",
  "colors": { "ink": "#f3e9d2", "copper": "#ff8a4b" },
  "elements": [
    { "type": "text", "text": "{hour}:{minute}", "font": "display", "size": 120,
      "color": "ink", "x": 205, "y": 230, "anchor": "center" }
  ]
}
```

| Key | Meaning |
|---|---|
| `format` | Always `1`. |
| `name` | Shown in Settings. Up to 31 characters. |
| `background` | Optional, black by default. **Keep it black:** on this AMOLED a black pixel is off and costs no battery. |
| `colors` | Your palette: up to 16 names for `"#rrggbb"` values. Anywhere a color is asked for, use a name from here or a `"#rrggbb"` directly. |
| `elements` | Up to 64, drawn in order: later ones cover earlier ones. |

### Every element

| Key | Meaning |
|---|---|
| `type` | `text`, `rect`, `circle`, `line`, `stripes`, `arc`, `hand` or `group`. |
| `x`, `y` | Where it goes, in pixels from the top-left of the screen (or of its group). |
| `anchor` | Which point of the element `x`/`y` names: `top_left` (the default), `top`, `top_right`, `left`, `center`, `right`, `bottom_left`, `bottom`, `bottom_right`. Circles and arcs default to `center`. Anchor text that changes width on the side that must stay put. |
| `color` | The fill, text or line color. |
| `opacity` | 0 to 100, default 100. |
| `show_when` | Show the element only while a [condition](#conditions) holds. |
| `states` | Up to 4 "while this is true, look like this instead" entries: `{"when": "battery_low", "color": "danger"}`. Each has a `when` and any of `color`, `text` (text elements) and `"hidden": true`. The first that holds wins. |

### The types

| Type | Extra keys |
|---|---|
| `text` | `text` (may hold [tokens](#tokens)), `font` (`display` = Jost Bold, `label` = Jost Semibold, the default, `mono` = IBM Plex Mono, `symbols` = icons), `size` in pixels (8 to 240, default 24), `letter_spacing` in pixels, `"uppercase": true`. |
| `rect` | `width`, `height`, `radius`, `border`: `{"color": ..., "width": 2}`. With a `border` and no `color` it is an outline. |
| `circle` | `diameter`, `border`. |
| `line` | `points`: 2 to 8 `[x, y]` pairs relative to the element's `x`/`y`; `width` (default 2). |
| `stripes` | `width`, `height`, `pitch` (from one stripe's start to the next), `thickness`, `"vertical": true`. |
| `arc` | A ring that fills with a value. `diameter`, `width`, `source` (`battery`, `second`, `minute`, `hour`), `start_angle` (degrees clockwise from 12 o'clock, default 0), `sweep_angle` (how far a full value reaches, default 360), `track_color` (the unfilled part). |
| `hand` | A clock hand from the centre `x`/`y`. `source` (`hour`, `minute`, `second`), `length`, `tail` (how far it sticks out behind the centre), `width`. |
| `group` | `width`, `height`, `radius`, and its own `elements`. A group draws nothing: it **clips** what is inside it. A circle inside a group half its size is a quarter-round. |

### Tokens

Put these in a `text`. An unknown token is refused when the face loads.

| Token | Shows | | Token | Shows |
|---|---|---|---|---|
| `{hour}` | `04` or `16`, following the 12/24-hour setting | | `{day}` | `5` |
| `{hour_plain}` | `4` | | `{day_padded}` | `05` |
| `{minute}` | `08` | | `{month}` | `May` |
| `{second}` | `36` | | `{month_long}` | `May`, `September` |
| `{ampm}` | `AM` / `PM`; empty in 24-hour mode | | `{month_number}` | `05` |
| `{weekday}` | `Sat` | | `{year}` | `2027` |
| `{weekday_long}` | `Saturday` | | `{battery}` | `82` (add the `%` yourself) |
| `{unread}` | unread notifications: `3` | | | |

Icons, for a text with `"font": "symbols"`: `{icon_phone}` (Bluetooth), `{icon_bell}`,
`{icon_charge}`. The symbols font also has digits, so `"{icon_bell} {unread}"` works.

Until the clock has been set, time and date tokens show `--`, and hands rest at 12.

### Conditions

For `show_when` and a state's `when`. Put `!` in front for "not": `"!phone_connected"`.

`clock_12_hour` · `clock_set` · `phone_connected` · `charging` · `unread` (at least one unread
notification) · `battery_low` (under 20 %, not charging) · `battery_critical` (under 10 %, not charging)

## Good to know

- **Seconds cost battery.** A face with `{second}`, a seconds hand or a seconds arc is redrawn
  every second while the screen is on. Without them the watch sleeps until the minute turns.
  The preview tells you which kind a face is.
- **Digits are not all the same width** in Jost. Anchor big digits on the edge that sits next
  to something else (`"anchor": "right"`), and check the `night` scene: `23:47` is wider than `10:08`.
- **Stay 24 px from the sides** and clear of the corners; the preview shows what the glass cuts off.
- **Big text is drawn when first shown.** The first time a 180-pixel digit appears it is rendered
  from the font; after that it comes from a cache.
- **The house looks:** PlonkWorks (`workshop`, `dial`) is flat shapes, overlap and stripes in
  cream, copper, turquoise and mustard, with stripes never behind text. PlonkLab (`neon`) is
  cyan for data and pink for captions and alerts. A face file carries its own palette, so it
  is the one place outside `theme.c` where colors are written down.
