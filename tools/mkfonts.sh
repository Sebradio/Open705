#!/bin/bash
# The fonts of the radio's screens (src/ui/fonts), from the Montserrat TTFs
# that come with LVGL. Run again after changing a size or the characters.
#
# Nothing under 12 px: the stock firmware's smallest text (meter scales) is
# 8 px from baseline to cap top, which Montserrat gives at 12 px.
set -e
cd "$(dirname "$0")/.."
F=src/third_party/lvgl/demos/multilang/assets/fonts
O=src/ui/fonts
PY=${PYTHON:-python}
rm -f $O/*.c
$PY tools/mkfont.py $F/Montserrat-SemiBold.ttf 12 ui_font_semi_12 $O/semi_12.c
$PY tools/mkfont.py $F/Montserrat-SemiBold.ttf 14 ui_font_semi_14 $O/semi_14.c
$PY tools/mkfont.py $F/Montserrat-Bold.ttf     16 ui_font_bold_16 $O/bold_16.c
$PY tools/mkfont.py $F/Montserrat-Bold.ttf     18 ui_font_bold_18 $O/bold_18.c
# the caller's callsign on the call card (radio_ui.c)
$PY tools/mkfont.py $F/Montserrat-Bold.ttf     28 ui_font_bold_28 $O/bold_28.c
# the frequency: digits and the dot only, every digit the same width
$PY tools/mkfont.py $F/Montserrat-SemiBold.ttf 60 ui_font_freq_60 $O/freq_60.c --chars "0123456789. -" --tabular
$PY tools/mkfont.py $F/Montserrat-SemiBold.ttf 36 ui_font_freq_36 $O/freq_36.c --chars "0123456789. -" --tabular
