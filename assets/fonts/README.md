# Fonts

Empty on purpose. The engine draws its interface with its built-in font (Aileron, CC0) unless it
finds a font file here: the build copies this folder beside the PC program (`ui\`), and on the Vita
the game reads `ux0:data/TheSimsVita/ui`.

`tools/make_font_file.py` makes such a file from a font on your own computer, for your own use
(for instance the game's own interface font). Don't commit font files you have no licence to share.
