#!/bin/bash
# crop.sh page x0 y0 x1 y1 name [dpi]: render a region (in PDF points) to name.png
p=$1; x0=$2; y0=$3; x1=$4; y1=$5; name=$6; r=${7:-220}
s() { python3 -c "print(int($1*$r/72))"; }
pdftoppm -f $p -l $p -r $r -x $(s $x0) -y $(s $y0) -W $(s "($x1-$x0)") -H $(s "($y1-$y0)") -png -singlefile ~/sm705.pdf ~/fpga/sm/$name
