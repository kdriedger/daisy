# 7zFM on DAISY (`w64/linux`) — Implementation Plan (Items 4–10)

This plan covers the remaining open items in [NIGHTQUEUE.md](NIGHTQUEUE.md) (items 4–10) to bring 7-Zip's File Manager (`7zFM.exe`) to a working, interactive, cleanly exiting state under `w64/linux`. Every root cause below is grounded in live traces, disassembly of `build/linux/gui/gui-7zFM/gui-7zFM`, and line-level inspection of the current source tree.

## Standing Constraints (Apply to Every Step)

- **Back up before editing:** `cp <file> <file>.bak-<YYYY-MM-DD>` before any edit; never commit `.bak-*` files (`git add -A -- . ':(exclude)*.bak-*'`).
- **Local commits only:** commit locally with `.git/COMMIT_<name>.txt` and `git commit -F`; never push.
- **Keep `w64/crt.c` untouched:** `w64/crt.c` currently has an uncommitted `_CxxThrowException` `musttail` fix (lines 798–818). Do **not** revert, stage, or extend it.
- **Keep the suite green after every step:** `bash tests/linux/gui/run.sh` must pass after every step. Whenever a step modifies shared runtime files (`w64/linux/plat.c`, `w64/linux/u32.c`, `w64/linux/g32.c`, `w64/pro.c`, `w64/k32.c`), also run the Vulkan D3D lanes:
  - `bash tests/linux/d3d9/run.sh`
  - `bash tests/linux/d3d11/run.sh`
  - `bash tests/linux/d3d12/run.sh`
- **No fabricated results:** if an API cannot be implemented faithfully on Linux (e.g., NT privileges, Explorer drag-and-drop), fail with the real Win32/HRESULT error code rather than returning fake success, and record exact errors observed.

---

## Baseline Observations (2026-12-13)

Running `SDL_VIDEODRIVER=offscreen W64_EXC=1 DAISY_EVENTS="1500:close" build/linux/gui/gui-7zFM/gui-7zFM` currently produces:
1. **11 runtime `MISSING` calls:** `ntdll!NtQueryInformationProcess`, `ole32!OleInitialize`, `ADVAPI32!OpenProcessToken`, `USER32!InsertMenuItemW`, `KERNEL32!FreeResource`, `GDI32!CreateBitmapIndirect`, `USER32!GetPropW`, `USER32!SetPropW`, `USER32!RemovePropW`, `USER32!DrawEdge`, `ole32!RegisterDragDrop`.
2. **Load-time `W64_MISSING=1` reveals 6 already-implemented GDI functions missing `USER32` aliases:** `DrawTextW`, `DrawTextExW`, `FrameRect`, `InvertRect` (and `A` variants) are exported under `gdi32` in `w64/linux/g32.c` without `W64ALIAS(gdi32, user32, ...)`.
3. **Window tree at first `GetMessageW` (inspected in gdb):**
   - `FM` (`0x2301574f0`): `768x576`, `cw=768 ch=556 mh=20`, `shown=1`, `proc=0x1400492f0`
   - Main `ToolbarWindow32` (`0x2303ced60`): **`wh=1x1`, `proc=0x0`** (dead zombie window!)
   - `7-Zip::Panel` (`0x2303bed30`): `xy=(0,1)`, `768x555`, `shown=1`
   - `SysListView32` (`0x2303bf3a0`): `xy=(0,22)`, `768x516`, `shown=1`, `proc=0x14000bb9c` (subclassed over native `lv_proc`)
   - `ReBarWindow32` (`0x2303bfe90`): **`xy=(-256,-194)`**, `768x22`, `proc=0x200036b00` (clipped off-screen!)
   - Header `ToolbarWindow32` (`0x2303c94d0`, child of ReBar): `xy=(0,0)`, `23x22`, `proc=0x200020ba0`
   - `ComboBoxEx32` + child `combobox`: created, immediately self-destructed (`WM_DESTROY`) after `GetPropW`/`SetPropW`/`RemovePropW` failed and `"combobox"` class was missing.
   - `msctls_statusbar32` (`0x2309c7010`): `xy=(0,538)`, `768x17`, `proc=0x200018350`
   - **No `SysTreeView32` exists anywhere in `7zFM.exe`** (verified zero ASCII or UTF-16LE occurrences in the binary; see Step 4).
4. **On `WM_CLOSE` (`1500:close`):** `gui-7zFM` does **not** hang — it crashes with **`UNHANDLED exception 0xe06d7363`** (`type .H`, C++ `throw 1`) from `7zfm.exe+0x66d63` and calls `_exit(71)` (`w64/seh.c:105`), bypassing `PostQuitMessage(0)` and `atexit(lp_dump)` so no `DAISY_SHOT` is written.

---

## Step 1 — Fix `WM_DESTROY` Parent-Before-Child Order, `WM_NCDESTROY` Delivery, and `LVM_GETCOLUMNW` `LVCF_ORDER`

- **Advances NIGHTQUEUE:** Item #4 (`WM_CLOSE must end 7zfm`), Item #10 (`Exit cleanly`)
- **Files and functions to touch:**
  - `w64/linux/u32.c`:
    - `destroy_win` (lines 148–165):
      1. Send `WM_DESTROY` (`0x0002`) to `w` **first**, while all of `w->kids` are still alive and valid.
      2. Then recursively destroy children (`while (w->kids) destroy_win(w->kids);`).
      3. Deliver `WM_NCDESTROY` (`0x0082`) **before** setting `w->dead = 1` (re-entry is already blocked by `w->dying = 1`), so `lg_send` does not drop `WM_NCDESTROY`.
      4. Then set `w->dead = 1`, kill timers, clear focus/capture, unlink from parent, call `lp_close(w)` if `!w->parent`, `unreg(w)`, and `free(w)`.
    - `lv_proc` (`case 0x1019: case 0x105f:`, lines 1815–1820):
      - When `mk & 0x20` (`LVCF_ORDER`), write `*(int *)(p + 36) = (int)wp;` (offset 36 = `0x24` is `LVCOLUMNW.iOrder` on x64).
  - `w64/linux/plat.c`:
    - `lp_present` (line 438): add `|| w->dying` to the early-return guard (`if (!w->sw || !w->tx || !w->px || w->dead || w->dying) return;`) so tearing down child windows during `destroy_win` cannot overwrite `g_snap` with a half-destroyed frame before `atexit(lp_dump)` runs.
- **Why the current code fails (line-level evidence):**
  - `w64/linux/u32.c:152-153` destroys children before notifying the parent:
    ```c
    while (w->kids) destroy_win(w->kids);
    lg_send(w, 0x0002, 0, 0);
    ```
    On Windows, `DestroyWindow` sends `WM_DESTROY` to the parent *before* destroying its children. In `7zFM.exe`, `CPanel::OnDestroy` (`7zfm.exe+0x53920`) calls `CPanel::SaveListViewInfo` (`7zfm.exe+0x66cbc`) and then tail-calls `PostQuitMessage(0)` (`7zfm.exe+0x5392f`). Inside `SaveListViewInfo` (`7zfm.exe+0x66cfa..0x66d1e`), it sends `LVM_GETCOLUMNW` (`0x105f`) with `mask = 0x22` (`LVCF_WIDTH | LVCF_ORDER`) to its child `_listView`. Because `destroy_win` already freed `_listView`, `lg_win()` (`u32.c:29-32`) returns `0`, `SendMessageW` returns `0`, and `7zfm.exe+0x66d44..0x66d63` throws `int(1)` (`0xe06d7363`), killing the process with `_exit(71)` (`w64/seh.c:105`) before `PostQuitMessage(0)` or `atexit(lp_dump)` (`plat.c:260`) runs.
  - `w64/linux/u32.c:154,163` sets `w->dead = 1` before `lg_send(w, 0x0082, 0, 0)`. Because `lg_send` (`u32.c:141`) returns `0` whenever `lg_win(w)` is `NULL` (and `lg_win` at `u32.c:31` requires `!w->dead`), `WM_NCDESTROY` is **never** delivered to any window.
  - `w64/linux/u32.c:1815-1820` never handles `LVCF_ORDER` (`0x20`, offset 36), so `7zfm.exe+0x66d20` (`mov 0x9c(%rsp), %eax`) reads uninitialized stack memory for column order.
- **How to prove it:**
  - **Suite rung:** Update `tests/linux/gui/e7_listview.c` (or add `e9_destroy.c` to `tests/linux/gui/run.sh`): in the parent window's `WM_DESTROY`, send `LVM_GETCOLUMNW` (`LVCF_WIDTH | LVCF_ORDER`) to `g_lv`, assert return `1`, width `== 120`, `iOrder == 0`, and assert `WM_NCDESTROY` fires on both parent and child before `PostQuitMessage(0)`. Run `bash tests/linux/gui/run.sh`.
  - **7zFM verification:** Rebuild `gui-7zFM` via `DAISY_BUILD_ONLY=1 DAISY_PE_BASE=0x140000000 DAISY_DLLS="7z.dll 7-zip.dll" tools/gui_run.sh /tmp/7zip/7zFM.exe` and run:
    ```bash
    SDL_VIDEODRIVER=offscreen DAISY_EVENTS="1500:close" DAISY_SHOT=/tmp/7zfm_s1.png \
      timeout 15 build/linux/gui/gui-7zFM/gui-7zFM
    ```
    Assert exit code `0`, zero `UNHANDLED exception` lines, and `/tmp/7zfm_s1.png` written automatically by `lp_dump` with dimensions `768x576`.
- **Blast radius:**
  - **Touches shared runtime code used by `d3d9`/`d3d11`/`d3d12` lanes:** `destroy_win` (`u32.c`) and `lp_present` (`plat.c`). Every windowed D3D fixture closes via `WM_CLOSE` -> `DestroyWindow`. Must run `tests/linux/gui/run.sh`, `tests/linux/d3d9/run.sh`, `tests/linux/d3d11/run.sh`, and `tests/linux/d3d12/run.sh`.

---

## Step 2 — Implement the 11 Missing Startup Imports, Fix `MENUITEMINFOW` x64 Layout, and Export `USER32` Drawing Aliases

- **Advances NIGHTQUEUE:** Item #5 (`The remaining missing imports 7zfm asks for`), also unblocks #6 (Toolbar/ReBar/ComboBoxEx) and #8 (Icons).
- **Files and functions to touch:**
  - `w64/pro.c` (shared across Linux GUI/D3D builds; `w64/loader.c:127` maps `ntdll.dll` -> `KERNEL32.dll`):
    - `W64(KERNEL32, NtQueryInformationProcess, uint32_t, void *h, uint32_t cls, void *buf, uint32_t len, uint32_t *ret)`:
      - Validate `h` (`(intptr_t)h == -1` current process) and `buf`/`len`.
      - Implement `cls == 0` (`ProcessBasicInformation`, 48 bytes: fill `PebBaseAddress` from `w64_teb() + 0x60` and `UniqueProcessId = getpid()`), `cls == 7` (`ProcessDebugPort`, 8 bytes: `0`), `cls == 19` (`ProcessWx86Information`, 4 bytes: `0` — this is the exact call `comctl32.dll+0x2cc03` makes!), `cls == 26` (`ProcessWow64Information`, 8 bytes: `0`). Return `0xC0000004u` (`STATUS_INFO_LENGTH_MISMATCH`) if `len` is too small and `0xC0000003u` (`STATUS_INVALID_INFO_CLASS`) for unsupported classes.
    - `W64(advapi32, OpenProcessToken, int, void *proc, uint32_t access, void **tok)`:
      - No NT token/privilege subsystem exists on Linux (and `GetTokenInformation` at `w64/pro.c:132` already fails with `ERROR_ACCESS_DENIED`). Set `err(5)` (`ERROR_ACCESS_DENIED`), zero `*tok` if non-NULL, return `0` (honest failure, no fake token handle). *(Verify with `7zFM`: 7zFM calls `OpenProcessToken` to request `SeLockMemoryPrivilege` for large-page allocations and cleanly falls back to normal allocations when denied.)*
    - `W64(ole32, OleInitialize, uint32_t, void *reserved)` and `W64(ole32, OleUninitialize, void, void)` (plus `CoInitialize`, `CoUninitialize`, `CoTaskMemFree` which `7zFM.exe` also imports and currently only exist in macOS `w64/sys.m:54-56,83-85`):
      - Maintain a per-thread refcount (`static __thread int t_ole_init`): `OleInitialize(NULL)` / `CoInitialize(NULL)` increments and returns `0` (`S_OK`) on 0->1, `1` (`S_FALSE`) if already initialized, or `0x80070057u` (`E_INVALIDARG`) if `reserved != NULL`. `OleUninitialize`/`CoUninitialize` decrements. `CoTaskMemFree` calls `free(p)`.
    - `W64(ole32, RegisterDragDrop, uint32_t, void *hwnd, void *target)` and `W64(ole32, RevokeDragDrop, uint32_t, void *hwnd)`:
      - Do not return fake `S_OK` if drag-and-drop is unsupported: validate `hwnd` (return `0x80040102u` `DRAGDROP_E_INVALIDHWND` if invalid) and return `0x80004001u` (`E_NOTIMPL`), consistent with `DoDragDrop` at `w64/gap.c:165` which already returns `0x80004001u`. *(Confirm 7zFM ignores non-`S_OK` from `RegisterDragDrop` without leaking or crashing.)*
  - `w64/linux/u32.c`:
    - `U(FreeResource, int, void *h)` + `W64ALIAS(user32, KERNEL32, FreeResource)` right next to `LockResource` (`u32.c:841-846`): Win32 `FreeResource` is an obsolete no-op that returns `0` on success (compare `w64/menu.h:16`).
    - `SetPropW`, `GetPropW`, `RemovePropW` (and `A` wrappers): port the mutex-guarded, dynamically-growing `(hwnd, name/atom, HANDLE)` table from `w64/user32.m:206-213`, supporting both string names (case-insensitive per Win32) and integer atoms (`(uintptr_t)n < 0x10000`). Clear all properties for `w` inside `destroy_win` so freed HWND pointers never alias stale properties.
    - `GetMenuItemInfoW` (`u32.c:1278-1305`), `InsertMenuItemW`, `SetMenuItemInfoW` (plus `EnableMenuItem`, `CheckMenuItem`, `CheckMenuRadioItem`, `RemoveMenu` which 7zFM imports for dynamic menu updates):
      - Fix the x64 `MENUITEMINFOW` byte offsets and `MIIM_*` bitmasks to match Win64 ABI (verified in `w64/menu.h:65-69`):
        - Offsets: `cbSize` +0, `fMask` +4, `fType` +8, `fState` +12, `wID` +16, `hSubMenu` +24, `hbmpChecked` +32, `hbmpUnchecked` +40, `dwItemData` +48, `dwTypeData` +56, `cch` +64, `hbmpItem` +72.
        - Masks: `MIIM_STATE=0x01`, `MIIM_ID=0x02`, `MIIM_SUBMENU=0x04`, `MIIM_CHECKMARKS=0x08`, `MIIM_TYPE=0x10`, `MIIM_DATA=0x20`, `MIIM_STRING=0x40`, `MIIM_BITMAP=0x80`, `MIIM_FTYPE=0x100`.
      - Implement `InsertMenuItemW` inserting at position `pos` (when `bypos` is true, or before item with `id`, appending if out of range) using a shared `msetinfo` helper, and call `lp_menu_update` if the modified menu is attached to a top window.
    - `U(DrawEdge, int, gdc *d, int32_t *r, uint32_t edge, uint32_t flags)`:
      - Draw outer (`BDR_RAISEDOUTER=1`, `BDR_SUNKENOUTER=2`) and inner (`BDR_RAISEDINNER=4`, `BDR_SUNKENINNER=8`) 1px bevel edges on sides selected by `BF_LEFT(1) | BF_TOP(2) | BF_RIGHT(4) | BF_BOTTOM(8)`, fill interior if `BF_MIDDLE(0x800)` with `COLOR_BTNFACE`, and inset `*r` if `BF_ADJUST(0x2000)` (use `GetSysColor` colors: `COLOR_3DHILIGHT`, `COLOR_3DLIGHT`, `COLOR_3DSHADOW`, `COLOR_3DDKSHADOW`, `COLOR_BTNFACE`).
  - `w64/linux/g32.c`:
    - `G(CreateBitmapIndirect, void *, const uint8_t *bm)`: read x64 `BITMAP` (`bmWidth` +4, `bmHeight` +8, `bmPlanes` +16, `bmBitsPixel` +18, `bmBits` +24) and call `w_gdi32_CreateBitmap`.
    - Fix `CreateBitmap` (`g32.c:515-519`): remove `(void)bits;` and decode `bits` when non-NULL (1bpp monochrome, 8/24/32bpp; note `CreateBitmap` rows are **2-byte word aligned** `((w * bpp + 15) / 16) * 2`, top-down!).
    - Add missing `W64ALIAS(gdi32, user32, ...)` exports right after lines 383–447 for `DrawTextW`, `DrawTextA`, `DrawTextExW`, `DrawTextExA`, `FrameRect`, `InvertRect` (matching `W64ALIAS(gdi32, user32, FillRect)` at `g32.c:435`).
- **Why the current code fails (line-level evidence):**
  - All 11 functions hit `w64_missing` (`w64/loader.c:172-188`) and return `0` without performing their work.
  - `w64/linux/u32.c:1289-1302` uses wrong offsets (`+40`, `+48`, `+56`, `+32`) and wrong `MIIM_*` masks (`mask & 1` for `fType`, etc.) for x64 `MENUITEMINFOW`.
  - `w64/linux/g32.c:518` has `(void)bits;`, discarding initial bitmap pixels.
  - `w64/linux/g32.c:383-447` registers `DrawTextW`/`DrawTextExW`/`FrameRect`/`InvertRect` only under `gdi32`, whereas Windows exports them from `USER32.dll` (even `u32.c:425-427` notes this in a comment, but only `FillRect` was aliased). As a result, `comctl32.dll`'s `StatusBar`, `Toolbar`, and `ReBar` drawing calls silently fail.
- **How to prove it:**
  - **Suite rung:** Add `e9_imports.c` to `tests/linux/gui/run.sh`:
    - `SetPropW`/`GetPropW`/`RemovePropW` with both string name and atom `(LPCWSTR)0x1234` -> assert exact round-trip and `NULL` after remove.
    - `InsertMenuItemW` + `GetMenuItemInfoW` inserting a new top-level menu item and submenu item -> assert `cch`, string contents, `wID`, `hSubMenu`, and `pngcheck.py` sees the inserted bar item.
    - `DrawEdge` (`EDGE_SUNKEN`, `BF_RECT | BF_MIDDLE | BF_ADJUST`) -> assert `*r` inset by 2px and `pngcheck.py` sees distinct top-left shadow and bottom-right highlight bands.
    - `CreateBitmapIndirect` (1bpp checkerboard) + `BitBlt` -> `pngcheck.py` verifies non-solid pattern pixels.
    - Call `USER32!DrawTextW` and `USER32!FrameRect` directly -> verify pixels in PNG and zero `MISSING` in log.
  - **7zFM verification:** Run `gui-7zFM` with `DAISY_EVENTS="1500:close"` and assert **zero `w64: MISSING` lines** in stderr, exit code `0`, and inspect `/tmp/7zfm_s2.png` (status bar now draws bevel edges and text via `USER32!DrawEdge` + `USER32!DrawTextW`, and 7zFM menus contain items added via `InsertMenuItemW`). Log what each newly implemented import unblocked.
- **Blast radius:**
  - Touches `w64/pro.c`, `w64/linux/u32.c`, and `w64/linux/g32.c` — all linked into `d3d9`/`d3d11`/`d3d12` lanes. Most changes are additive exports that previously hit `missing_stub`; `GetMenuItemInfoW` and `CreateBitmap` fixes are narrowly scoped. Re-run `tests/linux/gui/run.sh` plus all three D3D suites.

---

## Step 3 — Fix Toolbar, ReBar, and Child-Window Geometry + Lazy `comctl32.dll` Class Registration

- **Advances NIGHTQUEUE:** Item #6 (`Toolbar`), also fixes `ReBarWindow32` and `ComboBoxEx32` path bar inside `7-Zip::Panel`.
- **Files and functions to touch:**
  - `w64/linux/u32.c`:
    - `wcscmp_l` / `cls_find` (lines 120–125): make class-name comparison **case-insensitive** (ASCII/UTF-16 `towlower`), because Windows class names are case-insensitive (`comctl32.dll` creates `"combobox"` lowercase).
    - `create_win` (lines 238–261):
      - Handle integer class ATOMs (`(uintptr_t)cls < 0x10000`, matching `0xc000 + i` returned by `reg_cls` at line 133) instead of dereferencing `cls` in `cx_utf16` (line 243).
      - On `cls_find(c) < 0`: look up loaded `comctl32.dll` via `w64_module("comctl32.dll")` + `w64_proc(m, "RegisterClassNameW")`; if present, call `WCALL(reg_fn, c)` and retry `cls_find(c)`. If still unregistered after that, return `NULL` (or keep fallback only if needed — verify no existing test creates an unregistered class!).
    - `win_origin` (line 383), `GetWindowRect` (line 464), `ClientToScreen` (line 465), `ScreenToClient` (line 466):
      - Distinguish **window origin** vs **client origin**: a child window's `(x, y)` is relative to its parent's **client** area, and a top-level window's client area starts at `(w->x, w->y + w->mh)`.
      - `win_client_origin(w, &x, &y)`: walk `k = w` up to root, summing `k->x` and `k->y + k->mh` (since `mh` is 0 for children and `MENU_BAR_H` for a top window with a menu).
      - `GetWindowRect(h, r)`: for a top window, `(w->x, w->y, w->x + w->ww, w->y + w->wh)`. For a child window (`w->parent != NULL`), get parent's client origin `(px, py)` via `win_client_origin(w->parent, &px, &py)` and return `(px + w->x, py + w->y, px + w->x + w->ww, py + w->y + w->wh)`.
      - `ClientToScreen` / `ScreenToClient`: add/subtract `win_client_origin(w)` (not just `w->x, w->y + w->mh`).
      - `MapWindowPoints` (lines 384–392): use `win_client_origin` for both `from` and `to`.
    - `SetWindowPos` (lines 468–478):
      - Fix the size-change check at line 474: compare `ow != w->ww || oh != w->wh` (not `oh != w->ch`, which was always true when `w->mh > 0`).
      - Send `WM_WINDOWPOSCHANGING` (`0x0046`) and `WM_WINDOWPOSCHANGED` (`0x0047`) if `!(f & 0x0400)` (`SWP_NOSENDCHANGING`), because `comctl32.dll`'s `ReBarWindow32` and `ToolbarWindow32` constrain their own height in `WM_WINDOWPOSCHANGING` / lay out bands in `WM_WINDOWPOSCHANGED`.
    - Missing `USER32` helpers imported by `comctl32.dll` (from `W64_MISSING=1`):
      - `RedrawWindow` (invalidate + optional `UpdateWindow` if `RDW_UPDATENOW`), `AdjustWindowRect` / `AdjustWindowRectEx` (no non-client border except optional menu bar height when `bMenu` is true), `EnableWindow` / `IsWindowEnabled` (`WS_DISABLED = 0x08000000` in `w->style`), `GetDoubleClickTime` (`500`), `EnumChildWindows` (walk `w->kids`), `SubtractRect`, `IsZoomed` (`0`).
    - `sys_classes` (lines 1873–1878): register minimal `"ComboBox"` and `"Edit"` system classes (handling `WM_CREATE`, `WM_SETTEXT`/`WM_GETTEXT`, `CB_RESETCONTENT`/`CB_ADDSTRING`/`CB_SETCURSEL`/`CB_GETCURSEL`/`CB_GETDROPPEDSTATE`, `WM_PAINT`, ported from `w64/ctl.h`) so `ComboBoxEx32` in 7zFM's `ReBarWindow32` creates cleanly instead of self-destructing.
  - `w64/linux/plat.c`:
    - `composite_kids` (lines 415–430): verify sibling paint order. Because `mkwin` (`u32.c:214`) prepends each child to `parent->kids` (`newest -> oldest`), iterating `w->kids` head-to-tail paints older siblings *on top* of newer siblings. Composite recursively in reverse (tail-to-head) so `GW_HWNDFIRST` (head of `kids`) paints last (on top), matching Windows Z-order.
- **Why the current code fails (line-level evidence):**
  - **Main toolbar is `1x1` with `proc=0x0`:** `7zFM.exe` calls `InitCommonControls()` (`COMCTL32.dll!#17`, which at `0x20002c6f0` is a 1-instruction `ret 0`) and immediately calls `CreateWindowExW("ToolbarWindow32", ..., 0, 0)` before calling `InitCommonControlsEx`. In `w64/linux/u32.c:212-213`, `cls_find("ToolbarWindow32")` misses and creates a dead window with `w->proc = 0`, which drops `TB_BUTTONSTRUCTSIZE` (`0x41e`), `TB_SETIMAGELIST` (`0x430`), `TB_ADDBUTTONSW` (`0x444`), and `TB_AUTOSIZE` (`0x421`). Calling `comctl32.dll!RegisterClassNameW` (exported at ordinal 89, RVA `0x2ca80`) on a class miss is the exact mechanism Windows `user32` uses to lazily register common controls.
  - **`ReBarWindow32` and its child header toolbar are placed at `xy=(-256, -194)`:** `w64/linux/u32.c:464-466` (`GetWindowRect`, `ClientToScreen`, `ScreenToClient`) only read `w->x, w->y` without walking `w->parent`, and `win_origin` (`u32.c:383`) omits `w->mh`. When `ReBarWindow32` runs `GetWindowRect` -> `MapWindowPoints(NULL, parent, &rc, 2)`, it subtracts `win_origin(panel) = (128, 97)` twice, landing at `(-256, -194)` and getting clipped out of `composite_kids` (`plat.c:424-428`).
  - **`ComboBoxEx32` destroys itself:** It creates child `"combobox"` (lowercase), which fails both because `"ComboBox"` is absent from `sys_classes()` (`u32.c:1873-1878`) and because `wcscmp_l` (`u32.c:124`) is case-sensitive.
- **How to prove it:**
  - **Suite rung:** Add `e10_geometry.c` to `tests/linux/gui/run.sh`:
    - Create a top-level window at `(80, 60)` with a menu bar (`mh=20`), a child at `(10, 15)`, and a grandchild at `(5, 7)`.
    - Assert `GetWindowRect(grandchild)` == `(95, 102, ...)`, `ClientToScreen`/`ScreenToClient` are exact inverses, and `MapWindowPoints(NULL, child, &rc, 2)` recovers `(5, 7)` (zero drift).
    - Create a `"combobox"` (lowercase) child and verify it creates, stores/returns text, and paints in the captured PNG.
  - **7zFM verification:** Rebuild and run `gui-7zFM` with `DAISY_EVENTS="1500:close"` and `DAISY_SHOT=/tmp/7zfm_s3.png`:
    - Confirm via gdb/trace: main `ToolbarWindow32` has `proc=0x200020ba0` and height > 20px (not `1x1`); `ReBarWindow32` sits at `xy=(0, 0)` (not `(-256, -194)`); `ComboBoxEx32` stays alive.
    - `pngcheck.py` on `/tmp/7zfm_s3.png` verifies non-uniform toolbar button chrome/separators below the menu bar (`y=20..70`) and the panel header rebar above the list view.
- **Blast radius:**
  - **Touches shared runtime code used by `d3d9`/`d3d11`/`d3d12` lanes:** `u32.c` (`create_win`, `GetWindowRect`, `ClientToScreen`, `ScreenToClient`, `SetWindowPos`) and `plat.c` (`composite_kids`). Dear ImGui (`g1`/`g2`, `h4`, `i4_imgui`) uses `ClientToScreen`/`ScreenToClient`/`GetWindowRect` on top-level windows (`parent == NULL`, where `win_client_origin` matches the previous `(w->x, w->y + w->mh)`). Must run `tests/linux/gui/run.sh`, `tests/linux/d3d9/run.sh`, `tests/linux/d3d11/run.sh`, and `tests/linux/d3d12/run.sh`.

---

## Step 4 — Reconcile Item 7 ("Tree Pane"): Verify 7zFM Dual-Panel Mode (`F9`) & ReBar Path Bar (and Optional `SysTreeView32` Check)

- **Advances NIGHTQUEUE:** Item #7 (`Tree pane`) — **with a factual correction based on binary inspection.**
- **Why Item 7 as written cannot match `7zFM.exe` (evidence):**
  - Scanning `/tmp/7zip/7zFM.exe` for both ASCII and UTF-16LE `"SysTreeView32"` yields **zero hits**. The only `"Tree"` string in `7zFM.exe` is at file offset `0xd0454` (`"Is Tree"`, a list-view property column name alongside `"Deleted"`, `"SHA-1"`, `"SHA-256"`).
  - Unlike Windows Explorer, 7-Zip File Manager has **no left folder tree pane**. Its layout is:
    - Single-panel (default) or **2-panel side-by-side** (`F9` / `View -> 2 Panels`), each panel being a `7-Zip::Panel` containing a `ReBarWindow32` (Up-button `ToolbarWindow32` + `ComboBoxEx32` path bar), `SysListView32`, and `msctls_statusbar32`.
- **Files and functions to touch:**
  - `w64/linux/u32.c`:
    - Add `GetScrollInfo`, `SetScrollInfo`, `ShowScrollBar`, `EnableScrollBar`, `GetScrollPos`, `SetScrollPos`, `GetScrollRange`, `SetScrollRange` (all listed in `W64_MISSING=1` for `comctl32.dll`, needed by `comctl32.dll`'s `SysTreeView32` / `ComboBoxEx32` / list scrolling). Store per-window `SB_HORZ`/`SB_VERT` `{min, max, page, pos}` on `lgwin` (or in a small helper struct).
    - Verify `TranslateAcceleratorW` (`u32.c:1320-1336`): fix two subtle bugs found on inspection:
      1. Line 1326 checks `!f && !key && !cmd` as the end-of-table sentinel, whereas Win32 `RT_ACCELERATOR` marks the last entry with **`f & 0x80`** (`FLASTKEY`) and each resource entry is **8 bytes** (`uint16_t fVirt, key, cmd, pad`), NOT 6 bytes (`t += 6` at line 1334)! Because of `t += 6`, every accelerator after entry 0 is read misaligned — breaking `F9` (2 Panels), `Ctrl+C`, `Enter`, `Backspace`, etc.!
      2. Lines 1327–1331 ignore `FSHIFT (0x04)`, `FCONTROL (0x08)`, `FALT (0x10)` modifier state checks against `g_lp_down[]`, and mis-route `FCONTROL` (`f & 8`) to `WM_SYSCOMMAND` (`0x0112`) instead of `WM_COMMAND` (`0x0111`)!
- **How to prove it:**
  - **Suite rung:** Add an accelerator check in `tests/linux/gui/run.sh` (or in `e8_menu.c`) verifying multi-entry `RT_ACCELERATOR` 8-byte stride + modifier checks (`F9` / `Ctrl+X`).
  - **7zFM verification:**
    - Drive `gui-7zFM` with `DAISY_EVENTS="800:keydown:0x78 850:keyup:0x78 1500:close"` (`VK_F9 = 0x78`) and `DAISY_SHOT=/tmp/7zfm_s4_2panel.png`.
    - Confirm via gdb/trace that 7zFM creates two `7-Zip::Panel` children side-by-side (`x=0` and `x~384`), both with visible `ReBarWindow32` + `ComboBoxEx32` path bar + `SysListView32` + `msctls_statusbar32`, and `pngcheck.py` verifies both panels paint in the PNG.
    - Also confirm (if a `SysTreeView32` smoke test is desired for `comctl32.dll` itself) that `CreateWindowExW("SysTreeView32", ...)` resolves via Step 3's `RegisterClassNameW` hook and paints.
    - Update `NIGHTQUEUE.md` #7 (only when implementing!) to record that 7zFM has no `SysTreeView32` and that 2-panel + path-bar layout is proven instead.
- **Blast radius:**
  - `u32.c` (`TranslateAcceleratorW`, scrollbar state). Not exercised by `d3d9`/`d3d11`/`d3d12` lanes; still run `tests/linux/gui/run.sh` and the D3D lanes.

---

## Step 5 — Icons & ImageLists: Fix GDI Bitmap/Blit Pipeline and Wire `LVM_SETIMAGELIST` / `SHGetFileInfoW`

- **Advances NIGHTQUEUE:** Item #8 (`Icons`).
- **Files and functions to touch:**
  - `w64/linux/g32.c`:
    - `GetObjectW` (line 546): populate the x64 `BITMAP` struct (`bmType=0`, `bmWidth=b->w`, `bmHeight=b->h`, `bmWidthBytes=b->stride`, `bmPlanes=1`, `bmBitsPixel=(uint16_t)b->bpp`, `bmBits=b->px` at offset 24) for `GK_BMP`, and `LOGFONTW` (`lfHeight`, `lfWeight`, `lfItalic`) for `GK_FONT` — returning `32` (`sizeof(BITMAP)`) or `92` (`sizeof(LOGFONTW)`).
    - `CreateDIBitmapFromResource` (lines 258–278):
      - Fix R/B channel swap at line 274: DIB palette `RGBQUAD` is `{B, G, R, 0}`, so `0x00RRGGBB` is `e[2] << 16 | e[1] << 8 | e[0]` (currently `e[0] << 16 | e[1] << 8 | e[2]`, which swaps red and blue on all 4bpp/8bpp bitmaps — including 7zFM's toolbar bitmaps IDs `100..106` and `150..156`!).
      - Fix 4-byte DIB row alignment at lines 272–273: `size_t rowbytes = ((size_t)o->w * bpp + 31) / 32 * 4;` (currently `((o->w + 7) / 8)` corrupts 13x13 1bpp bitmap ID `190`!).
      - Respect `biClrUsed` at `bi + 32` when computing the pixel `bits` offset at line 265.
      - Preserve original `o->bpp` and palette (optional `uint32_t pal[256]`) so `GetDIBColorTable`/`SetDIBColorTable` work on indexed bitmaps.
    - `BitBlt` (lines 488–499):
      - Implement the standard GDI ternary ROPs used by `comctl32.dll`'s `ImageList_Draw`: `SRCCOPY` (`0xCC0020`), `SRCAND` (`0x8800C6`), `SRCPAINT` (`0xEE0086`), `SRCINVERT` (`0x660046`), `NOTSRCCOPY` (`0x330008`), `SRCERASE` (`0x440328`), `DSTINVERT` (`0x550009`), `BLACKNESS` (`0x000042`), `WHITENESS` (`0xFF0062`), `PATCOPY` (`0xF00021`).
      - Handle 1bpp monochrome source -> color destination expansion per GDI spec: source `0` maps to destination `d->text`, source `1` maps to destination `d->bk` (critical for `ImageList_Draw` mask blitting!).
    - Add missing GDI32 helpers used by `comctl32.dll` (`W64_MISSING=1`): `GetCurrentObject`, `GetClipBox`, `GetDIBColorTable`, `SetDIBColorTable`, `SetDIBits`, `GetBitmapBits`, `SetPixelV`.
  - `w64/linux/u32.c`:
    - Implement real `LoadIconW`, `LoadImageW` (`IMAGE_BITMAP=0`, `IMAGE_ICON=1`, `LR_LOADMAP3DCOLORS`, `LR_CREATEDIBSECTION`), `GetIconInfo`, `DrawIconEx`, `CopyIcon`, `CopyImage` (decoding `RT_GROUP_ICON` type 14 + `RT_ICON` type 3 and `RT_BITMAP` type 2 from PE resources, ported from `w64/menu.h:21-29` and `w64/draw.h`).
    - In `lv_proc`:
      - Add `void *il_big, *il_small, *il_state;` to `lview` (`u32.c:1620`), store/return them in `LVM_GETIMAGELIST` (`0x1002`, line 1714) and `LVM_SETIMAGELIST` (`0x1003`, line 1715).
      - In `lvtext` / a new `lvimg` helper (lines 1635–1652): when `t->i[i].img == -1` (`I_IMAGECALLBACK`), send `LVN_GETDISPINFOW` with `LVIF_IMAGE` (`2`) and read back `*(int *)(b + 60)`.
      - In `WM_PAINT` (lines 1855–1868): if `t->il_small` is set and `img >= 0`, call `comctl32!ImageList_Draw` (or `ImageList_DrawEx`) at `(X + 2, y + 1)` and shift column-0 text right by `18` px.
  - `w64/pro.c`:
    - Replace `NO(shell32, SHGetFileInfoW, 0, 0)` (line 238) with a minimal real implementation: lazily create a 16x16 and 32x32 system `HIMAGELIST` via `comctl32!ImageList_Create` + `ImageList_AddMasked` populated with 4 clean synthesized icons (0=folder, 1=file, 2=archive, 3=drive). When `SHGFI_SYSICONINDEX` (`0x4000`) is set, write `iIcon` into `SHFILEINFOW` (+8) based on attributes/extension and return the `HIMAGELIST`; when `SHGFI_ICON` (`0x100`) is set, write `hIcon` (+0) via `ImageList_GetIcon` and return `1`.
- **Why the current code fails (line-level evidence):**
  - `w64/linux/g32.c:546` (`GetObjectW`) memsets the output `BITMAP` to all zeros, so `comctl32.dll`'s `ImageList_AddMasked` sees `bmWidth == 0, bmHeight == 0` and adds nothing.
  - `w64/linux/g32.c:272-274` swaps R and B on 4bpp/8bpp DIBs and miscomputes row stride on 1bpp/4bpp widths not divisible by 8/2.
  - `w64/linux/g32.c:488-499` (`BitBlt`) has no `SRCAND`/`SRCPAINT` and no 1bpp monochrome-to-color expansion, breaking masked icon drawing.
  - `w64/linux/u32.c:684-686` (`LoadIconW`/`LoadImageW`) return a fake integer or `0`.
  - `w64/linux/u32.c:1714-1715,1861-1866` (`lv_proc`) drops `LVM_SETIMAGELIST` and never draws item icons.
  - `w64/pro.c:238` returns `0` for `SHGetFileInfoW`, so 7zFM never obtains a system image list for its file panel.
- **How to prove it:**
  - **Suite rung:** Add `e11_icons.c` to `tests/linux/gui/run.sh`:
    - Verify `GetObjectW` returns exact `bmWidth`, `bmHeight`, `bmBitsPixel` on a bitmap created via `CreateBitmapIndirect` / `CreateCompatibleBitmap`.
    - Verify `BitBlt` with `SRCAND` (1bpp mask) + `SRCPAINT` (color icon) preserves background outside the mask and draws exact RGB colors inside (no R/B swap), checked with `pngcheck.py`.
    - Verify `SysListView32` `LVM_SETIMAGELIST` stores/returns the handle and shifts column-0 text right.
  - **7zFM verification:** Capture `/tmp/7zfm_s5.png` from `gui-7zFM` and run `pngcheck.py`:
    - Toolbar band (`y=20..70`): assert colored pixels from 7zFM's 7 toolbar icons (e.g., green `+` Add icon, blue `-` Extract icon, red Delete icon — confirming both non-blank rendering and correct RGB channel order).
    - List view band (`y=95..500`): assert icon pixels in the left 18px gutter next to rows.
- **Blast radius:**
  - **Touches shared runtime code used by `d3d9`/`d3d11`/`d3d12` lanes:** `w64/linux/g32.c`, `w64/linux/u32.c`, `w64/pro.c`. D3D frames upload via `lp_frame_argb` (not `BitBlt`), but `e1`, `e5`, `e6`, `e7`, `e8` and ImGui rely on `g32.c`/`u32.c`. Re-run all 4 suites (`gui`, `d3d9`, `d3d11`, `d3d12`).

---

## Step 6 — List View Sorting (`LVM_SORTITEMS`, Header Clicks), Double-Click/Enter Navigation, and Driving a Real `.7z` Archive

- **Advances NIGHTQUEUE:** Item #9 (`Open an archive: open a .7z, list its entries in the panel, sort a column`).
- **Files and functions to touch:**
  - `w64/linux/u32.c`:
    - `lv_proc`:
      - Add `case 0x1030:` (`LVM_SORTITEMS`) and `case 0x1051:` (`LVM_SORTITEMSEX`): sort `t->i[0..t->n)` using a thread-local `WINAPI64 int (*cmp)(int64_t, int64_t, int64_t)` + `lParamSort` thunk (same pattern as `qsort` in `w64/crt.c:195-198`), passing `(a->lp, b->lp, wp)` for `0x1030` (or item indices for `0x1051`). Update `t->focus`/`t->mark` to track the moved focused item and call `lg_invalidate(w, 0, 1)`. Return `1`.
      - In `case 0x201:` (lines 1831–1838): when `y < hd` (click on column header), compute the clicked column `col` by summing `t->c[0..t->nc).w` and send `LVN_COLUMNCLICK` (`-108`) in an `NMLISTVIEW` (`iItem = -1`, `iSubItem = col`) to `w->parent`.
      - In `case 0x100:` (`WM_KEYDOWN`, lines 1824–1830): send `LVN_KEYDOWN` (`-155`, `NMLVKEYDOWN` with `wVKey = (uint16_t)wp`) to `w->parent`, and for `VK_RETURN` (`0x0d`) send `NM_RETURN` (`-4`) so pressing Enter opens a selected folder or `.7z` archive.
  - `w64/linux/plat.c`:
    - `btn_at` (lines 673–701): track last left-click `(win, time, x, y)`; when a second left-button-down lands on the same window within `500ms` and `<= 4px` and `(w->style` / class style has `CS_DBLCLKS = 0x8`, which `SysListView32` sets at `u32.c:1876`), post `0x0203` (`WM_LBUTTONDBLCLK`) instead of `0x0201`.
  - `w64/k32.c` (or `w64/pro.c`):
    - Implement `W64(KERNEL32, GetLogicalDriveStringsW, uint32_t, uint32_t n, uint16_t *buf)` returning `"C:\\\0\0"` (length 4), eliminating the missing import when 7zFM navigates up to Computer/drives root.
- **Why the current code fails (line-level evidence):**
  - Live `gui-7zFM` trace shows `u32: 0x24466f190 msg 1030 wp 1400ba808 lp 5369167144` (`LVM_SORTITEMS`); `u32.c:1871` returns `0` without sorting.
  - `w64/linux/u32.c:1831-1838` calls `lvhit` (`u32.c:1690`), which returns `-1` for `y < hd`, so clicking a column header never emits `LVN_COLUMNCLICK` (`-108`).
  - `w64/linux/plat.c:683-684` only ever emits `0x201`/`0x202` for left clicks — `WM_LBUTTONDBLCLK` (`0x203`) is never generated, and `u32.c:1824-1830` never emits `NM_RETURN` (`-4`) or `LVN_KEYDOWN` (`-155`), so neither double-clicking nor pressing Enter can open an archive from the file list.
- **How to prove it:**
  - **Suite rung:** Extend `tests/linux/gui/e7_listview.c` (or add `e12_lv_sort.c` to `tests/linux/gui/run.sh`):
    - Populate 3 unsorted items (`"zeta"`, `"alpha"`, `"mid"`), script a click on column 0 header -> assert `LVN_COLUMNCLICK` fires -> handler calls `LVM_SORTITEMS` -> assert `LVM_GETITEMTEXTW(0)` is `"alpha"` (and clicking again reverses to `"zeta"`).
    - Script a double-click (`down`/`up`/`down`/`up` within 100ms) -> assert `NM_DBLCLK` (`-3`) fires; script `VK_RETURN` -> assert `NM_RETURN` (`-4`) fires.
  - **Real archive verification on `gui-7zFM`:**
    1. Build a small test archive `/tmp/test_daisy.7z` containing 3 files with distinct names and sizes (`aaa.txt`, `mmm.bin`, `zzz.log`) using `/tmp/7zip/7z.exe` (or host `7z`).
    2. Run `gui-7zFM` with the archive path argument (mapped through `W64_ROOT=/tmp` as `C:\test_daisy.7z`), verifying `7z.dll` loads cleanly, the archive opens, and all 3 entries appear in the list view (`DAISY_SHOT=/tmp/7zfm_arch_before.png`).
    3. Run a second pass scripting a click on the Name column header (reverse sort) or Size column header (`DAISY_SHOT=/tmp/7zfm_arch_sorted.png`) and assert via `pngcheck.py` (or trace of `LVM_SORTITEMS` / `LVN_GETDISPINFOW` row 0 text) that the row order changed.
- **Blast radius:**
  - `lv_proc` changes in `u32.c` only affect `SysListView32` (not used by D3D lanes).
  - Double-click detection in `plat.c:683` (`btn_at`) IS in shared `plat.c` used by `d3d9`/`d3d11`/`d3d12` and `e2_input.c`; gating it strictly on the target window class having `CS_DBLCLKS` (`0x8`) keeps `e2_input` and D3D fixtures unaffected. Re-run all 4 suites (`gui`, `d3d9`, `d3d11`, `d3d12`).

---

## Step 7 — End-to-End Clean Exit & Full Regression Verification

- **Advances NIGHTQUEUE:** Item #10 (`Exit cleanly: close the window, process ends with status 0, DAISY_SHOT written on the way out`).
- **Files and functions to touch:**
  - `tests/linux/gui/run.sh`: ensure all new rungs (`e9`–`e12`) are in `IMPL` and green; optionally add a non-default `7zfm` target (invoked explicitly via `bash tests/linux/gui/run.sh 7zfm` when `/tmp/7zip/7zFM.exe` is present) so CI without `/tmp/7zip` stays self-contained while 7zFM gets a one-command regression check.
  - `w64/linux/u32.c` / `w64/linux/plat.c`: fix any remaining shutdown leaks or stray messages uncovered during full interactive close (`WM_CLOSE`, `Alt+F4`, and `File -> Exit`).
- **Why this needs an explicit final gate:**
  - After Steps 1–6, 7zFM runs with real `comctl32.dll` controls, `7z.dll` loaded, active `HIMAGELIST`s, window properties, and dynamic menus. Closing the window after opening and sorting a real `.7z` archive exercises `CPanel::SaveListViewInfo`, `7z.dll` archive release, `RemovePropW` cleanup, `DestroyMenu`, `PostQuitMessage(0)`, `w64_run` returning `0`, and `atexit(lp_dump)` writing `DAISY_SHOT` without the manual gdb `composite_kids` workaround noted in `NIGHTQUEUE.md:71-73`.
- **How to prove it:**
  - Run all 4 test suites:
    - `bash tests/linux/gui/run.sh`
    - `bash tests/linux/d3d9/run.sh`
    - `bash tests/linux/d3d11/run.sh`
    - `bash tests/linux/d3d12/run.sh`
  - Run the end-to-end 7zFM check (open `/tmp/test_daisy.7z`, sort column, close via `DAISY_EVENTS="...:close"`, and a second run closing via `File -> Exit` or `Alt+F4`):
    - Exit status **`0`** (no `timeout`, no signal, no `UNHANDLED exception`).
    - Zero `w64: MISSING` lines in stderr.
    - `DAISY_SHOT` PNG written automatically (`768x576`), passing `pngcheck.py` assertions across menu bar, toolbar with colored icons, panel rebar + path bar, list view with sorted archive entries + icons, and status bar.
- **Blast radius:** Test harness only unless a shutdown edge case requires a small `u32.c`/`plat.c` fix.

---

## Items Out of Reach or Requiring Scope Reframing

1. **NIGHTQUEUE Item #7 (`SysTreeView32` left tree pane in 7zFM):** Out of scope as stated because **`7zFM.exe` does not have a `SysTreeView32` pane** (verified zero occurrences in the binary). The genuine remaining layout targets in 7zFM are the `ReBarWindow32`/`ComboBoxEx32` path bar (Step 3) and `F9` 2-panel mode (Step 4). `SysTreeView32` itself can still be verified via `comctl32.dll` in a standalone fixture once Step 3's `RegisterClassNameW` hook and Step 4's scrollbar APIs land.
2. **Modal Win32 Dialogs & Common File Chooser (`DialogBoxParamW`, `CreateDialogParamW`, `comdlg32!GetOpenFileNameW`, `comctl32!PropertySheetW`, `SHELL32!SHBrowseForFolderW`):** `u32.c:1338-1339` stubs dialog creation and `comdlg32` is unimplemented. Interactive `File -> Open` picker, `Extract` options dialog, and `Tools -> Options` property sheets are **out of reach** for this queue without a full `DLGTEMPLATE`/`DLGTEMPLATEEX` dialog engine. Item #9 ("Open an archive") is fully achievable without them by opening a `.7z` via CLI argument or double-clicking / pressing Enter in the directory list view.
3. **OS Shell Drag-and-Drop, Network Shares (`MPR.dll`), Explorer Context Menus (`SHGetDesktopFolder`), and NT Privileges/ACLs (`OpenProcessToken`, `Lsa*`, `GetFileSecurityW`):** No Windows shell or NT security subsystem exists on Linux. These must return honest Win32/HRESULT failure codes (`ERROR_ACCESS_DENIED`, `E_NOTIMPL`), never fake success.
4. **Native Windows Shell Icons (`SHGetFileInfoW`):** Real Windows `shell32.dll` icon resources do not exist on Linux; Step 5 uses a synthesized 4-icon system `HIMAGELIST` (folder/file/archive/drive) so the `comctl32` imagelist and `SysListView32` icon pipeline works end-to-end honestly.
