# Fonts

Include `fonts.h` for the proportional Open Sans used in the 10 px system
rows. Only `fonts.cpp` includes the generated definition so the font is
stored once in flash. U8g2 supplies the ride and PIN fonts directly.
The 16 × 16 status bitmaps live in `OBS-Icons.h`.

The `OpenSans-Regular_7.h` file was generated from
[`OpenSans-Regular.ttf`](https://fonts.google.com/specimen/Open+Sans) using the following bash statement:

``` bash
otf2bdf OpenSans-Regular.ttf -p 7 > OpenSans-Regular_7.bdf
u8g2/tools/font/bdfconv/bdfconv -f 1 -n OpenSans_Regular_7 -o OpenSans-Regular_7.h OpenSans-Regular_7.bdf
```
