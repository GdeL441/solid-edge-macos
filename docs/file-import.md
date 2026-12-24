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

## 4. Tested

With the setting, files opened by script (`Documents.Open`) unless noted. The times include about 1.5 s for answering the
"New" dialog, in which Solid Edge asks for a template.

| Test | Result |
|---|---|
| STEP cube | opens, 7.4 s |
| Creo part (`.prt.2`, 0.2 MB) | opens, 5.5 s |
| STEP assembly (50 MB) | opens, 40.9 s, 31 top-level occurrences |
| Small STEP part through the user interface | opens |
| Part, sheet metal, assembly, draft: open, save, save as, reopen | works |

**Not tested:** Creo assemblies inside Solid Edge, other import formats, files on network drives, large native assemblies,
file locking between several users, and whether imported geometry is complete and exact.
