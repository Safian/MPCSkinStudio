# MPC Skin Studio — Projekt Review (2026-12-27)

## 1. Összefoglaló & Metrikák

- **Kódbázis mérete:** 212 Dart fájl az `app/lib/` alatt, 49 tesztfájl az `app/test/` alatt.
- **Statikus analízis:** `flutter analyze --no-pub` **0 hibával / 0 figyelmeztetéssel** lefutott (`No issues found!`).
- **Erőforrás-kezelés:** 0 kezeletlen `StreamSubscription` / `Timer` / `addListener` szivárgás található a projektben; a dialógusokban létrehozott `TextEditingController`-ek (`ai_budget_helpers.dart`, `ai_design_team.dart`, `studio_settings_dialog.dart`) megfelelően `finally` blokkban vannak `dispose()`-olva.
- **Munkakönyvtár állapota:** A fő checkoutban 34 nem commitolt fájl van (valószínűleg egy másik folyamat/ügynök félkész módosításai) — minden javítást külön worktree-ből kell végezni, és kizárólag a saját fájlokat szabad `git add <fájlok>` paranccsal színpadra állítani (`git add -A` tilos).

---

## 2. Talált hibák és hiányosságok

### P1 — UI / Design inkonzisztencia (`StudioModal` & `StudioTokens` hiányosságok)
Bár az új `StudioModal` és `StudioTokens` (`context.studio`) rendszer elkészült, a projektben még erős a megosztottság:
- **66** régi `AlertDialog` / `SimpleDialog` hívás van **17** `StudioModal`-lal szemben.
- Mindössze **7** fájl használja a központi `context.studio` tokeneket, míg **41** fájl közvetlen `Theme.of(context)` és egyedi fix színeket használ.
- **Kiemelt, felhasználó által gyakran látott dialógusok, amelyek még `AlertDialog`/`SimpleDialog`-ot használnak:**
  - `app/lib/widgets/workspace_sync_controls.dart` (Pull/Push célválasztó, 164. sor)
  - `app/lib/widgets/dropdown_list_panel.dart` (292., 354. sor)
  - `app/lib/github_dialog.dart` (186. sor)
  - `app/lib/projects.dart` (5 db dialógus: 225., 269., 392., 442., 911. sor)
  - `app/lib/palette_editor.dart` (39., 151., 428. sor)
  - `app/lib/asset_manager.dart` (80., 152. sor)
  - `app/lib/widgets/midi_cc_dialog.dart` (51., 214. sor)
  - `app/lib/component_library.dart` (188. sor), `app/lib/label_text_dialog.dart` (40. sor), `app/lib/gpu_preview.dart` (105. sor), `app/lib/artwork_repair.dart` (197., 266. sor), `app/lib/widgets/skin_diff_sheet.dart` (169. sor)

### P1 — Nyelvi inkonzisztencia (magyar szövegek az angol UI-ban)
Az alkalmazás felülete angol nyelvű, de néhány újabb dialógusba magyar szöveg maradt:
- `app/lib/widgets/workspace_sync_controls.dart`:
  - `165. sor`: `'Pull — Honnan húzzuk le?'` / `'Push — Hová toljuk fel?'`
  - `197–205. sor`: `'Legyen alapértelmezett Pull forrás'`, `'Legyen alapértelmezett Push cél'`, `'Hosszan nyomva bármikor módosítható.'`
  - `222., 226. sor`: `'Alapértelmezett törlése'`, `'Mégse'`
- `app/lib/widgets/dropdown_list_panel.dart`:
  - `318., 368. sor`: `'Mégse'` (és környező magyar gomb-/címkeszövegek, ha vannak)

### P2 — Fix hex színek `StudioTokens` helyett
Néhány központi komponensben még kézzel beírt hex színek szerepelnek a `context.studio` tokenek (`success`, `warning`, `surface0`, stb.) helyett:
- `app/lib/widgets/workspace_mpc_badge.dart:62-63` (`0xff65e3ae`, `0xff006849`, `0xffffcf83`, `0xff824700`)
- `app/lib/widgets/workspace_play_hud.dart:276-287` (`0xff593b00`, `0xffffe2a8`, `0xffffcf83`, `0xff704000`)
- `app/lib/projects.dart:826` (`0xff0b0d11`)

### P2 — Csendes hibaelnyelések (`catch (_) {}`)
Több helyen üres `catch (_) {}` nyeli el a hibát minden naplózás nélkül, ami nehezíti a telefonos/desktop hibakeresést:
- `app/lib/project_thumbnail.dart:68,165`
- `app/lib/document_preview.dart:70`

Ezeknél érdemes `StudioLog.warn(...)` hívással naplózni a hiba okát.

### P3 — Architektúra & karbantarthatóság (későbbi refaktorra)
6 fájl meghaladja az 1000 sort, érdemes később modulokra bontani őket:
- `app/lib/core/skin_edits.dart` (1544 sor)
- `app/lib/mpc/lan_dialog.dart` (1259 sor)
- `app/lib/features/ai/ai_chat_actions.dart` (1252 sor)
- `app/lib/widgets/connections_dialog.dart` (1236 sor)
- `app/lib/mpc/lan_device.dart` (1080 sor)
- `app/lib/projects.dart` (1072 sor)

---

## 3. Javítási terv (P1 + P2 csomag workernek)

1. **Angol UI egységesítése:** `app/lib/widgets/workspace_sync_controls.dart` és `app/lib/widgets/dropdown_list_panel.dart` magyar feliratainak cseréje tiszta angol szövegekre.
2. **Kiemelt dialógusok átírása `StudioModal`-ra:** `workspace_sync_controls.dart`, `github_dialog.dart`, `dropdown_list_panel.dart`, valamint a `projects.dart` belső dialógusai.
3. **Fix hex színek cseréje `StudioTokens`-ra (`context.studio`):** `workspace_mpc_badge.dart`, `workspace_play_hud.dart`, `projects.dart`.
4. **Naplózás csendes `catch` ágakban:** `StudioLog.warn` hozzáadása a `project_thumbnail.dart` és `document_preview.dart` catch blokkjaihoz.
5. **Ellenőrzés:** `cd app && flutter analyze` (0 hiba) a munka végén, majd explicit fájllistás commit.
