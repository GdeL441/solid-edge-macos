# Track (c): glLogicOp, HUDController Creation, Conditions for the View-Cube Node

As of 2026-11-01. Static analysis only (`objdump`, Python `-I`); no Wine run. Addresses are RVAs (image base
0x180000000). “verified” = read in code, “inferred” = conclusion without complete proof. Work was stopped early at
the coordinator's request; open items are listed in Section 5.

## 1. glLogicOp (Original Question, Resolved)

- **verified:** `render.dll` 0x57520 calls `glLogicOp(GL_COPY 0x1503)` and `glDisable(GL_COLOR_LOGIC_OP 0x0BF2)` via
  the GL table (pointer in render 0x180247680, slots +0x4b0 and +0x200), followed by `SetROP2(hdc, R2_COPYPEN 0xD)`
  (0x575c6–0x575f6). This is a reset of the drawing mode. Afterward there is **no** `glGetError` and no
  capability check.
- `Visual.dll` and `igl.dll` also import `glLogicOp` directly. Those call sites were not inspected individually
  because the coordinator closed the question as answered (Section 6.3 (c) in `selection-rect-and-viewcube.md`).
- **Assessment:** This is unrelated to the HUD. That matches the fact that view cube and rectangle are also missing
  under llvmpipe, even though llvmpipe supports logicOp.
- Note on the tooling: The names in `re/gltab.pkl` are inaccurate for later slots. Example: slot 0x1808997a0 is
  `wglSwapIntervalARB/EXT` (Visual 0x23b02d) according to the resolver string, not “wglSaveBufferRegionARB”.
  Therefore verify the resolver string for GL names from `dis.py`.

## 2. HUDController Creation: No Wine Risk in Code

The measurement (4× `PostMessageW(…, HUD_REFRESH)`) shows that the controller exists. The static finding matches.

| Step | Address | Finding |
|---|---|---|
| Call | corevw 0x1a364 → thunk 0x86f8e → `JUtil!JCoCreateInstance` | verified; args: CLSID = IID = `{19600806-ABCD-1234-8000-…}`, `CLSCTX_INPROC_SERVER`, target JCoreView+0x4408 |
| Single attempt | corevw 0xd479 sets +0x4400 = 0x80070490; 0x1a328/0x1a334 only tries on this value and sets 0x8007139f beforehand | verified: a failure would be **permanent** and silent per JCoreView (only HRESULT at +0x4400) |
| JCoCreateInstance | JUtil 0x23d70 → `JCoGetClassObject` 0x23e80 → 0x21950 → `IClassFactory::CreateInstance` | verified. Special case: CLSID `{12ede2bc-ea3b-4c60-abcf-c3f962cba192}` returns S_OK with NULL (does not affect HUD) |
| Class cache | 0x21d10: loads `seclasses.dll!JRegisterSolidEdgeClasses` once, then `hashlookup`; module via GetModuleHandle or LoadLibrary (0x21fe0) and `DllGetClassObject`; only falls back to registry / `CoGetClassObject` (0x21b5c) on cache miss | verified |
| Factory | `Visual!DllGetClassObject` 0x506550, branch 0x506f59 → `ClassFactory<HUDController>` (vtable 0x6b91a8) | verified; same path as `CLSID_JRenderer` (0x506651), which demonstrably works |
| OnCreateInstance | Visual 0x4feed0: `new(0x90)` → constructor 0x1f73a0 → Init 0x1f9620 (only refcount −1, returns S_OK) → QI | verified; only fails on E_OUTOFMEMORY or QI |
| Constructor | Visual 0x1f73a0: vtables, two lists, `typeid` name with tracker 0x86880, creates transient container `{…-8006}` via XIHUDController+0x58 (0x1f7850 → `new(0x98)`, 0x1fa530) | verified: **no** GL, no resources, textures, shaders, D2D, WIC, fonts, or registry |

**Conclusion (verified):** There is nothing in the HUDController creation path that behaves differently under Wine or
Mesa. Shader compilation, textures, and fonts do not occur there.

## 3. View-Cube Node: Conditions in view.dvx 0x19740 (JView, r12 = this)

### 3.1 Function Entry (Before Fetching Controller)

| Address | Condition | On violation |
|---|---|---|
| 0x1982c | `0xb7e0(this, 0)` ≠ 0 | jump 0x1be62 (function exits) |
| 0x1983a | JView+0x4d8 == 0 (reentrancy guard, see 3.4) | 0x1be62 |
| 0x19849 | JView+0x1d8 == 0 | 0x1be62 |
| 0x19956–0x19960 | **View type:** JView+0x90 → vtable+0x48(&type) into −0x38(rbp). Only for type == 4 does a QI for `{3bb4e210-c6bb-11ce-a434-0800367e0502}` follow | — |
| 0x198f8–0x19915 | **Features JView+0x48c:** If the value is 0, it is fetched via JView+0xe8 → vtable+0x30(&+0x48c) | — |

### 3.2 Fetching Controller (0x19b0b–0x19c3d)

All conditions must hold, otherwise execution continues at 0x19d43 and **no** view-cube widget is created:

1. JView+0x90 ≠ 0
2. JView+0x4d8 == 0
3. View type ≠ 4
4. JView+0x498 == 0x80070490 (not yet attempted; set to 0 on success at 0x19c0a)
5. JView+0x4d0 == 0 (no controller yet)
6. JView+0x48c ≠ 0
7. **`JGetBufferRegionLevel(JView+0x48c) > 1`** (0x19b64/0x19b6d)

Afterward, QI via JView+0x78 for `{…-8000}` follows; the result is stored in JView+0x4d0.

**`Visual!JGetBufferRegionLevel`** (0x44c680, verified):
- Returns 2 if `DEBUG\ENABLE_BUFFER_REGIONS` (default 1) is set **and** feature bit 16 (0x10000) is set;
- otherwise 1 + bit 10 if `(f & 0x10010000) == 0x10000`;
- otherwise 0.

So without bit 16, the result is ≤ 1, and the view cube is not created.

### 3.3 Origin of Features JView+0x48c (Verified Except for Last Writer)

- JView+0xe8 is the interface `{9064842a-66e4-11ce-9a5e-0800369b4102}` (IJRenderSetup), obtained via QI at view 0x16c4f.
  It is provided by JCoreView+0x90 (`IJRenderSetupImp`, corevw QI 0x1a959–0x1a982; vtable 0x97fd8).
- Slot +0x30 is **`JCoreView::IJRenderSetupImp::GetSupportedFeatures`** (corevw 0x5b100): QI for `{85261840-…}`,
  then +0x18(1) for the render manager, then QI for `{9064842a-…}`, then its +0x30.
- In the render manager (render.dll, constructor 0x179f00), `CIJRenderSetupImp` (vtable 0x1f3740) sits at +0x58. The
  proxy branch 0x185488 only triggers with `ENABLE_PROXY_WRAPPER`.
  - Slot +0x30 = render **0x192da0**: `*pdw = *(this+0xce8)`, i.e., **JRenderManager+0xd40**.
- **Initial value:** render 0x17b163 in the constructor sets JRenderManager+0xd40 = **0x0100D007**. In this value,
  **bit 16 is not set** (bits 0, 1, 2, 12, 14, 15, and 24 are set).
  - Later, render 0x194269 (`mov %eax,0xd40(%rsi)`) writes a computed value. That computation has **not been
    analyzed**.
  - Only if bit 16 (`JRENDER_HARDWARE_BACKINGSTORE`) is added there will the view cube be created.
- **Backing-store mode in Visual** (0x20e350, called from 0x20b034 and 0x221a22; verified):

  | Return value | Meaning |
  |---|---|
  | 1 | `glNewBufferRegion` (GL_KTX_buffer_region) |
  | 2 | `wglCreateBufferRegionARB` |
  | 3 | FBO (`glBlitFramebuffer`) |
  | 5 | none |
  | 0 | no context |

  The vendor check 0x20e470 reads `glGetString(GL_VENDOR)`.
  - Under Wine/Mesa, the KTX functions are missing. Verified by `logs/run-gl.log`: “glNewBufferRegion not found”, etc.,
    as well as `wglGetProcAddress(glDrawBufferRegion) → NULL` in `logs/mesa-zink-mesa-22.0.3-p.log`.
  - `glBlitFramebuffer` is present, so mode 3 (FBO). Correspondingly, the load log shows blit BACK→FBO.
  - **Not verified:** whether mode 3 leads to bit 16 in JRenderManager+0xd40.

### 3.4 Creating the Widget and Attach (0x19c43–0x19e58)

- 0x19c43–0x19d31: IHUDController+0x68 (FindWidget `{…-8002}`). If the widget is missing and Show (JView+0x630) ≠ 0,
  +0x58 (CreateWidget) follows.
  - In Visual this is 0x1f7850: `new(0x5b8)` and the HUDCamera constructor 0x1db2a0 (not analyzed).
  - Afterward: QI `{…-8002}` and JView-vtable+0x60 (apply settings).
- 0x19d43–0x19d5d: again JView+0x90 ≠ 0 and JView+0x1d8 == 0, otherwise exit.
- 0x19d63: For **view type == 4**, execution goes into a separate branch (0x19d6d–0x19e04: `0xb4a0`, QI IUnknown,
  vtable+0x80). This branch contains **no** Attach.
- **Attach** (0x19e09–0x19e58, verified):
  - requires JView+0x4d0 ≠ 0 (controller present);
  - if JView+0x490 == 0 and JView+0x4d8 == 0: then JView+0x4d8 = 1 (guard), call **Controller-vtable+0x38**
    (0x19e3f), store result in JView+0x490, then JView+0x4d8 = 0 (0x19e58);
  - if the result is 0, jump to 0x1bdfb.
  - The Attach body in Visual (at 0x1f9740 per Agent 1) was **not** analyzed here.
- Consequence: Attach (and thus the overlay list, see Agent 1) depends **only** on JView+0x4d0. JView+0x4d0 is only
  set in 3.2 and depends there on `JGetBufferRegionLevel > 1`.
- The selection rectangle creates its controller via corevw (JCoreView+0x4408). That is a **different** field from
  JView+0x4d0. An existing controller (HUD_REFRESH being posted) therefore does **not** mean that JView has fetched
  and attached it.

## 4. Assessment and Proposal

- **Main suspect (inferred, well-supported):** Condition 7 in 3.2. The features from JRenderManager+0xd40 lack bit 16
  under Wine/Mesa.
  - Then JView+0x4d0 remains 0, there is no Attach, the overlay list stays empty, and HUDCamera is never called.
  - This fits llvmpipe as well, since `GL_KTX_buffer_region` and `WGL_ARB_buffer_region` are missing there too.
  - On NVIDIA/AMD, `WGL_ARB_buffer_region` or `GL_KTX_buffer_region` is traditionally present. That is a plausible
    difference from Mesa.
  - The coordinator's measurement (“earlier check before 0x19b6a triggers”) does not contradict this, provided it
    refers to JView+0x48c or the return value.
- **One measurement run to decide:** Breakpoint (winedbg) on view.dvx **0x19b64**; read `ecx` there, which is
  JView+0x48c. Additionally inspect `rax` after return at 0x19b6a as well as fields JView+0x90/+0x4d8/+0x498/+0x4d0
  and −0x38(rbp).

  | Finding | Conclusion and change |
  |---|---|
  | Bit 16 missing | Statically trace render 0x194269 to see which condition sets bit 16. Then selectively have the opengl32 wrapper advertise and emulate `wglCreateBufferRegionARB`/`wglSaveBufferRegionARB`/`wglRestoreBufferRegionARB` (or KTX `glNewBufferRegion`…) via FBO. Test-only workaround, no guarantee: `DEBUG\ENABLE_BUFFER_REGIONS` does **not** help because bit 16 is still required |
  | Bit 16 present, another condition triggers | The cause lies in the fields from 3.1/3.2 (view type = 4? +0x498 already consumed?) rather than GL capabilities |

## 5. Open (Intentionally Not Pursued Further)

- render 0x194269: computation of features (bit 16);
- Visual 0x1f9740 (Attach), HUDCamera constructor 0x1db2a0;
- HUD shader path: `HUDCamera::Display` only uses immediate-mode GL (see main document), so no custom shader.
  Shader compilation errors are therefore not a candidate for the missing view cube (inferred, not fully verified).

Working files: `<scratch>/re-c/view_19740.txt`
(annotated listing of view.dvx 0x19740).
