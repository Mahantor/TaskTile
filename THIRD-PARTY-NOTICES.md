# Third-party notices

## nlohmann/json 3.11.3

- Location: `third_party/nlohmann/json.hpp`
- Use: versioned JSON serialisation for settings and the launcher list
- Licence: MIT (see the header of the file)

## MiSans (Xiaomi)

- Location: `resources/fonts/MiSansLatin-{Regular,Medium,Semibold}.ttf`,
  converted from the published WOFF2 web subsets (`resources/fonts/src/`)
- Use: the user interface typeface, embedded in `TaskTile.exe` and loaded with DirectWrite's
  in-memory font file loader. It is not installed on the system.
- Licence: the MiSans font licence (Xiaomi). Summary of the terms that apply here:
  - free use, including in commercial products;
  - the software must credit MiSans (TaskTile does this on the About page);
  - the font may not be adapted or re-developed, and may not be redistributed or sold on its
    own. The subset files are therefore shipped exactly as published — only the WOFF2
    container is removed so DirectWrite can read them — and they exist only inside the
    executable, never as a separate downloadable.
- The full licence text is in `resources/fonts/LICENSE-MiSans.txt`.

## Windows SDK / Direct2D / DirectWrite / Shell APIs

Part of Windows; used under the Windows SDK licence. No runtime redistribution is required.
