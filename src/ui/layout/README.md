# Screen layouts

The main screen is built from a layout file. `main.jsonc` here is built
into APP.BIN as the default. A copy on the SD card at
`\IC-705\LAYOUT.JSN` replaces it at start-up. To try a change without
building or restarting:

    python tools/ic705_update.py src/ui/layout/main.jsonc=LAYOUT.JSN --cmd "ui reload"

`ui reload [NAME]` reads `\IC-705\NAME` (LAYOUT.JSN by default), and
`ui default` goes back to the built-in layout. If the file has a mistake,
the screen stays as it was. The reason is shown at the bottom of the screen,
printed on the console and kept in `log`. For example:

    LAYOUT.JSN: line 38: unknown type "lable"; the layout shown stays

The card's FAT driver takes 8.3 names only. The file may be up to 32 KB.

## The format

JSONC is JSON that also allows `//` and `/* */` comments and a comma
before a closing bracket. Numbers are whole numbers. Strings take the
usual escapes, `·` included.

```jsonc
{
    "colors":     { "name": "#RRGGBB" or another colour, ... },   // optional
    "styles":     { "name": { property: value, ... }, ... },       // optional
    "background": { "top": colour, "bottom": colour },             // optional
    "main":       [ widget, ... ]                                  // the screen
}
```

A widget is an object with a `"type"`. Widgets inside a `panel` go in its
`"children"` list, and their positions are relative to the panel.

### Properties every widget takes

| property | value |
|---|---|
| `x`, `y` | position in pixels, from the parent's top left (or from the `align` point) |
| `align` | `top_left` (default), `top_mid`, `top_right`, `left_mid`, `center`, `right_mid`, `bottom_left`, `bottom_mid`, `bottom_right` |
| `id` | a name the program can find the widget by (the scope must be `"scope"`) |
| `style` | a name from `"styles"`; the widget's own properties win |

### Types

| type | properties | |
|---|---|---|
| `panel` | `w`, `h`, `bg`, `bg_top` (gradient), `border`, `border_width`, `radius`, `bind`, `tap`, `children` | a box; a 1-pixel-wide panel makes a rule; `"bg": "none"`: no fill, only a holder; with `bind` shown only while the value is on |
| `label` | `text`, `font`, `color`, `w`, `bind`, `tap` | text; with `w`, that wide and ending in "…" when longer |
| `chip` | `w`, `h`, `text`, `font`, `look`, `radius`, `bind`, `tap`, `id` | a small rounded tag; hidden while its bound text is empty |
| `freq` | `bind` | the large frequency readout with the step bar |
| `smeter` | `bind` | the S-meter arc, 124 × 74 |
| `meter` | `bind`, `w`, `compact` | the stock-style bar meter, 160 (or `w`) × 40: one bar, the S scale over it, under it a scale a touch moves on (Po, SWR, ALC, COMP, VD, ID); the bar reads S while receiving, the lower scale while transmitting. `compact: 1`: 22 high, as stock's enlarged-scope meter: "S/SWR" (S and the lower scale's tag) before the bar, the S scale over it (the lower scale's while transmitting) |
| `status_bar` | `bind` | the top line, 480 × 22: supply, GPS / Wi-Fi / Bluetooth / USB / SD icons, clock |
| `scope` | `id`, `y`, `h`, `expd_y` | spectrum and waterfall, 480 × `h` (117 if not given) from `y`; enlarged (EXPD) from `expd_y` to the same bottom. One at most |
| `softkeys` | `y`, `slots`, `values`, `keys`: up to 8 of `{ "name", "text", "bind", "tap", "hold" }` | the row of keys at the bottom; `hold`: what holding the key does; `slots`: each key as wide as one of that many across, the keys at the right (default: the keys fill the row); `values`: 0, the names alone (default: the bound value under the name) |

Fonts: `semi_10`, `semi_12`, `semi_14`, `bold_16`, `bold_18`, `bold_28` (Atkinson Hyperlegible), and `freq_36` (Saira, digits and
`.` only). `semi_10` is for meter and scope figures, as small as the stock screen's.

Chip looks: `off`, `on`, `cyan`, `green`, `outline`, `grey`; `key` and `key_on`: a raised key, grey or blue, white text (as the soft keys).

Colours: `"#RRGGBB"`, a name from `"colors"`, or one of the theme's:
`bg0`, `bg1`, `panel`, `panel_hi`, `key`, `key_hi`, `edge`, `fg`, `dim`,
`faint`, `cyan`, `amber`, `green`, `red`, `violet`.

### What the program supplies

`bind` names a value the program keeps up to date (app/radio_ui.c).
`tap` names what touching the widget does.

| bind | for | shows |
|---|---|---|
| `status` | status_bar | voltage, the icons, clock |
| `vfo` | label | "VFO A" |
| `tag_pamp`, `tag_nb`, `tag_nr`, `tag_att`, `tag_agc`, `tag_split` | label | the function's tag ("P.AMP1", "AGC-M") while it is on; empty when off |
| `band`, `mode_name` | label | the band key's name; the mode |
| `freq_text`, `s_text` | label | the frequency on one line, "438.500.00"; the signal, "S9+20" |
| `scope_normal`, `scope_expd` | panel | on while the scope is at its normal size (or hidden), or enlarged |
| `key_scope_view` | softkeys | the scope's pictures: "SP+WF", "SPEC", "WF"; on (cyan) while enlarged |
| `smeter` | smeter | the signal level |
| `meter` | meter | the signal, and while transmitting the meter readings |
| `tx_row` | panel | on while transmitting |
| `m_po`, `m_swr`, `m_id`, `m_vd`, `m_alc` | label | a meter in figures: "1.15 W", "0.60 A", "8.1 V"; "--" while receiving (Vd: always) or when not known (SWR and ALC: not calibrated yet) |
| `freq` | freq | the receive frequency and the tuning step |
| `band_mode` | chip, label | "BC · WFM" |
| `filter` | chip, label | the filter's width, "2.4k" (the default layout's chip draws a passband before it); empty when there is none (WFM) |
| `other_vfo`, `other` | chip, label | the other VFO's letter and frequency |
| `step` | label | "TS 100kHz" |
| `rit` | label | RIT offset; empty when off |
| `key_mode`, `key_filter`, `key_agc`, `key_nbnr`, `key_span`, `key_vfo`, `key_scope` | softkeys | the key's value, and whether it is on and can be touched; `key_nbnr`: the functions on ("NB NR"; in the digital voice modes the CALL setting), else "OFF" (the default layout has no FUNC soft key: the panel's FUNCTION key opens the popup) |

| tap | does |
|---|---|
| `mode` | opens the mode popup |
| `filter` | opens the filter popup, the filters of the mode the radio is in; nothing in a mode without them (WFM) |
| `agc` | the next AGC: FAST, MID, SLOW, then round again (each mode keeps its own) |
| `func` | opens the FUNC popup: P.AMP/ATT, NB, NR, NOTCH; in the digital voice modes P.AMP, CALL, HISTORY |
| `scope_mode` | the scope's window: CENTER (on the station) or FIX (moved a span at a time) |
| `span` | the scope's next span, as the stock SPAN key: ±2.5k, ±5k, ±10k, ±25k, ±50k, ±100k, ±250k, ±500k, then round again |
| `scope_expd` | the scope enlarged or back to normal (stock's EXPD), kept in the settings |
| `scope_view` | the scope's pictures: both, the spectrum alone, the waterfall alone, then round again; kept in the settings |
| `span_panel` | the SPAN popup: any width (presets, MULTI, FULL), CENTER/FIX, FIX edges by keypad (ui/span_popup.h) |

The popups (mode, band, FUNC, MULTI) are still laid out in C.
