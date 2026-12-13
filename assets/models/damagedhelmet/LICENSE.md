# Licence for the Damaged Helmet model

The Damaged Helmet is **not** covered by the repository's MIT licence. Its
files may be used **for non-commercial purposes only**, with attribution.

## Files this covers

- `assets/models/damagedhelmet/DamagedHelmet.gltf`
- `assets/models/damagedhelmet/DamagedHelmet.bin`
- `assets/textures/damagedhelmet/Default_albedo.jpg`
- `assets/textures/damagedhelmet/Default_normal.jpg`
- `assets/textures/damagedhelmet/Default_metalRoughness.jpg`
- `assets/textures/damagedhelmet/Default_AO.jpg`
- `assets/textures/damagedhelmet/Default_emissive.jpg`

Files the engine derives from them, such as cached geometry and compressed
textures, carry the same terms.

## Licences

Both licences apply, as stated by the Khronos glTF Sample Assets entry the
files were copied from:

| Copyright | Work | Licence | Full text |
|---|---|---|---|
| © 2016, theblueturtle_ | The original model, "Battle Damaged Sci-fi Helmet - PBR" | Creative Commons Attribution-NonCommercial 4.0 International (SPDX `CC-BY-NC-4.0`) | [LICENSE-CC-BY-NC-4.0.txt](LICENSE-CC-BY-NC-4.0.txt) |
| © 2018, ctxwing | The rebuild and conversion to glTF 2.0 | Creative Commons Attribution 4.0 International (SPDX `CC-BY-4.0`) | [LICENSE-CC-BY-4.0.txt](LICENSE-CC-BY-4.0.txt) |

## What this means

- **Non-commercial only.** Do not ship these files, or anything made from
  them, in a commercial product. A commercial project built on this
  repository has to remove the two folders above, the nodes of
  `Projects/Rendering Experiments/Scenes/TestPBR` that use them, and any
  helmet-derived entries under `Cache/Geometry` and every
  `Cache/TextureData_v*` folder (or exclude the whole `Cache` tree from the
  distribution).
- **Attribution.** Keep this file, the two licence texts and the credits
  above with any copy of the files.
- **No changes were made.** The files are unmodified copies of the `glTF`
  variant of the Khronos sample asset.

## Not covered

`DamagedHelmet.gltf.import.xml`, `README.md` and this file were written for
this project and are under the repository's MIT licence.

Sources are listed in [README.md](README.md).
