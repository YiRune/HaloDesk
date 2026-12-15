# HaloDesk island navigation assets

`lume-mark-white.svg` and `lume-mark-white.png` contain the original HaloDesk
monochrome brand emblem (split halo ring + central liquid-glass diamond prism,
rendered at 256 × 256 transparent white PNG). The legacy resource filename is
retained for compatibility with `island_assets.rc`.

`tool-clipboard.svg` and `tool-files.svg` are Lume's clipboard and file-staging
navigation drawings. Their PNGs are rendered at 128 × 128; inactive variants
retain the same artwork with reduced alpha. No external project assets are used.

Regenerate the PNGs with `tools/render-island-tool-icons.mjs` and an installed
`sharp` module (`LUME_SHARP_MODULE` may point to its module directory).
`island_assets.rc` embeds the five PNGs used by the native navigation.
