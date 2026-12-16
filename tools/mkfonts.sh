#!/bin/bash
# The fonts of the radio's screens (src/ui/fonts): the text in Atkinson
# Hyperlegible (Regular only for now: the bold_* sizes too, until the Bold
# TTF is added); the frequency in Saira SemiBold.
# Both from tools/fonts (SIL OFL 1.1). Run again after changing a size or
# the characters.
#
# The bar meter's and the scope's figures are 10 px, as small as the stock
# screen's; the rest of the text is 12 px and up.
set -e
cd "$(dirname "$0")/.."
R=tools/fonts/AtkinsonHyperlegible-Regular.ttf
S=tools/fonts/Saira-VF.ttf:Medium        # the arrows Atkinson has not (mkfont.py --fallback)
O=src/ui/fonts
PY=${PYTHON:-python}
rm -f $O/*.c
$PY tools/mkfont.py $R 10 ui_font_semi_10 $O/semi_10.c --fallback $S
$PY tools/mkfont.py $R 12 ui_font_semi_12 $O/semi_12.c --fallback $S
$PY tools/mkfont.py $R 14 ui_font_semi_14 $O/semi_14.c --fallback $S
$PY tools/mkfont.py $R 16 ui_font_bold_16 $O/bold_16.c --fallback $S
$PY tools/mkfont.py $R 18 ui_font_bold_18 $O/bold_18.c --fallback $S
# the caller's callsign on the call card (radio_ui.c)
$PY tools/mkfont.py $R 28 ui_font_bold_28 $O/bold_28.c --fallback $S
# the frequency: digits and the dot only, every digit the same width; Saira
# SemiBold, as OpenDMR's large frequencies (tools/fonts, SIL OFL 1.1)
$PY tools/mkfont.py tools/fonts/Saira-VF.ttf 60 ui_font_freq_60 $O/freq_60.c --chars "0123456789. -" --tabular --variation SemiBold --tight
$PY tools/mkfont.py tools/fonts/Saira-VF.ttf 36 ui_font_freq_36 $O/freq_36.c --chars "0123456789. -" --tabular --variation SemiBold --tight
