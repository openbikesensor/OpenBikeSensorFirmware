# Fonts

Include `fonts.h` to use Open Sans. Only `fonts.cpp` includes the generated
definitions so each font is stored once in flash. U8g2 supplies the ride
fonts directly. The 16 × 16 status bitmaps live in `OBS-Icons.h`.

The `OpenSans-Regular_*` files in this directory were generated from
[`OpenSans-Regular.ttf`](https://fonts.google.com/specimen/Open+Sans) using the following bash statement:

``` bash
for i in 7 14; do
otf2bdf OpenSans-Regular.ttf -p $i > OpenSans-Regular_$i.bdf
u8g2/tools/font/bdfconv/bdfconv -f 1 -n OpenSans_Regular_$i -o OpenSans-Regular_$i.h OpenSans-Regular_$i.bdf
done
```
