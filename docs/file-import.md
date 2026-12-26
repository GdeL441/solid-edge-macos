# Opening STEP and Creo Files – Cause and Fix

As of 2026-12-24. Solid Edge 2026 (226.00.01.04), MetalSharp Wine 17.0 (Wine 12.0-rc1).

## 1. Summary

- **Symptom:** Opening a `.stp`/`.step` or Creo (`.prt.N`) file shows "Template Not Found: The specified template cannot
  be accessed. Please specify another template." Nothing is imported. The templates are fine; the message is misleading.
- **Cause:** Before it imports, Solid Edge tries to open the file as one of its own documents (OLE compound file). It
  expects `STG_E_FILEALREADYEXISTS` (`0x80030050`) for any other kind of file and only then starts the translator. Wine's
  `StgOpenStorageOnILockBytes` returns `STG_E_INVALIDHEADER` (`0x800300FB`) instead.
- **Fix:** `UseILockByte=0` makes Solid Edge call `StgOpenStorage`, for which Wine does return `0x80030050`.
  `apply-config.sh` sets it (state token `import=v1`).

## 2. Failure path

| Step | Where |
|---|---|
| Open the document, start the import only on `0x80030050` | `jengine.dll+228726` (`OpenEx`), `+22eb65` (`OpenWithTemplateEx`) |
| Any other error: "Template Not Found" | `jengine.dll+22cf0d`, `+22fa80` |
| Read `UseILockByte` | `JUtil.dll+959f0` |
| Choose the route (`JStgOpenStorage`) | `JUtil.dll+a0860` |
| Route through `ILockBytes` (default) | `JUtil.dll+9ed70`, `+a1600` → `ole32!StgOpenStorageOnILockBytes` |
| Direct route (`UseILockByte=0`) | `JUtil.dll+a13c0` → `ole32!StgOpenStorage` |

**Measured**

- Wine's `StgOpenStorage` returns `0x80030050` for a STEP and a Creo part file, in every mode Solid Edge uses.
- Wine's `StgOpenStorageOnILockBytes` returns `0x800300FB` for the same files (`0x800300FF` in mode `0x40000`).
- `Documents.Open` without the fix shows the dialog and fails with `0x800300FB`, with the files on `C:` and on `Z:`. No
  translator DLL is loaded.

**Inferred**

- Windows returns `0x80030050` from `StgOpenStorageOnILockBytes` too. This follows from the check in `jengine.dll` and from
  the import working on Windows; the call itself was not tested there.
- The route table comes from disassembly, together with the results with and without the setting.

## 3. The setting

```
[HKEY_CURRENT_USER\Software\Siemens\Solid Edge\Version 226\DEBUG]
"UseILockByte"=dword:00000000
```

It is not limited to imports: it changes how Solid Edge opens every document on a local drive. Paths that Solid Edge
treats as network paths still take the `ILockBytes` route (from disassembly, not tested).

**Undo:** close Solid Edge, remove the `UseILockByte` line from `apply-config.sh`, then run in the repository folder:

```bash
( source ./env.sh; "$WINE" reg delete 'HKCU\Software\Siemens\Solid Edge\Version 226\DEBUG' /v UseILockByte /f )
```

Run it in a shell with your usual UTF-8 locale. Wine rewrites the prefix's regional settings from the locale at every
start; under the `C` locale they become US ones.

A cleaner fix would be in Wine: `StgOpenStorageOnILockBytes` should turn `STG_E_INVALIDHEADER` into
`STG_E_FILEALREADYEXISTS`, as `StgOpenStorage` already does. Not built or tested.

## 4. File types

Tested with `UseILockByte=0` in a copy of the prefix, by script (`Documents.Open`, `SaveCopyAs`). Sources: a part, a sheet
metal part, a four-part assembly and a draft from Solid Edge's Training folder, and a few files from other programs. For
"opens again", volume and size were compared with the source. Open times include about 1.5 s for answering the "New"
dialog, in which Solid Edge asks for a template.

| Type | Opens | Saves | Measured |
|---|---|---|---|
| Solid Edge par, psm, asm, dft | yes | yes | same after open, save, save as, reopen |
| Parasolid x_t, x_b | yes | yes | volume identical |
| PLMXML | yes | yes | volume identical; needs the `.x_b` files saved beside it |
| STEP | yes | yes | volume within 0.01 %; 50 MB assembly in 41 s; one freeze, see section 6 |
| IGES | yes | yes | volume within 0.02 %; drafts too |
| ACIS sat | yes | yes | volume within 0.02 %; two equal parts of the assembly came back as one |
| JT | yes | yes | facets, volume within 1 %; an assembly needs its folder of part files |
| STL | yes | yes | facets, volume within 0.4 %; for the unit see section 5 |
| OBJ | yes | yes | facets; size right, volume within 0.1 % (sheet metal part) |
| IFC | yes | yes | size right, as a nested assembly; volume not checked |
| DWG, DXF | yes | yes | from a draft, with the draft template; geometry not compared line by line |
| Creo prt.N, asm.N | yes | not offered | part in 5.5 s; assembly with 31 parts in 48 s; no reference to compare with |
| 3MF | no | yes | "No translator is available for this file type"; not in the Open list |
| DGN | no | not offered | same message; not in the Open list |
| PDF, U3D, FBX, XGL, KeyShot bip, sev, NX bkm | not tested | yes | only file header or size checked |
| CATIA V4 model, V5 catpart/catproduct | not tested | no | "You are not licensed to run this feature" |
| DSTV nc | not offered | no | same licence message |

**Not tested:** opening SolidWorks, Inventor, Revit, NX and CATIA files (no samples), 3D PDF, point clouds, files on network
drives, large native assemblies, file locking between several users. The dialogs themselves were only read for their type
lists; a small STEP part was also opened by hand.

**Inferred:** that 3MF and DGN cannot be opened is a limit of Solid Edge itself, because neither is in its Open list. Not
checked on Windows.

## 5. STL unit

An STL file does not store its unit. `Preferences/Translators/SESTL.ini` sets it, and the installed file says inches for
both directions:

```
Import Units=Inch     ; Inch, Millimeter or Meter
Export Units=Inch     ; Inch or Millimeter
```

**Measured** with these values: a file of 50 x 25 x 70 opened as 1270 x 635 x 1778 mm, and a 56.35 mm part was written as
2.219. 3MF is written in millimetres.

The comment in the installed file is wrong for opening. **Read in `SE3DTransOptions.dll`:** `Import Units` is compared with
`Inches`, `Millimeters` and `Meters`, and any other name, `Millimeter` too, counts as inches. `Export Units` is compared with
`Inch` and `Millimeter`.

`apply-config.sh` sets `Import Units=Millimeters` and `Export Units=Millimeter` once per prefix (state token `stl=mm-v2`),
and only where the value is still `Inch`. The original stays beside it as `SESTL.ini.orig`. A unit chosen later is not
overwritten. Files saved in inches before the change will open 25.4 times too small. The first version (`stl=mm-v1`) wrote
`Millimeter` for opening too, so files still opened in inches; the script corrects that value.

**Confirmed in Solid Edge:** an STL opens at its normal size. It comes in as one single face, which is
[how Solid Edge treats a mesh](https://blogs.sw.siemens.com/solidedge/dealing-with-mesh-bodies-in-solid-edge/), so separate
faces and edges can't be picked for measuring. Use a STEP file for that.

**Not tested:** saving an STL in Solid Edge with these values. The comparison was checked by running that function
of the DLL on its own with each name, and the script step on copies of the file.

**Inferred:** inches are Siemens' default on Windows too, as the file has the date of the installation files.
`Translators/SEEC/SESTL.ini`, by its folder name the copy for the Teamcenter client, is unchanged.

**Undo:** close Solid Edge and copy `SESTL.ini.orig` back over `SESTL.ini`.

## 6. Freeze after a STEP export

Seen once: Solid Edge stopped responding, without CPU use, right after it had written a complete STEP file. It did not
happen again in 38 further STEP exports.

- **Measured:** the main thread had begun to unload the STEP translator's DLLs, and Wine then reported two other threads
  waiting for its loader lock (`loader_section`).
- **Not known:** what the main thread was waiting for. A stack of the main thread during the freeze would show it.
