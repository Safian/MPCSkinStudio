# TUISkinDeck — Teljes UI/UX és Kódbázis Audit (2026-12-28)

## 1. Vezetői összefoglaló & Mért mutatók

- **Kódbázis mérete:** 212 Dart fájl az `app/lib/` alatt, 49 tesztfájl az `app/test/` alatt.
- **Statikus analízis:** `flutter analyze --no-pub` → **0 hiba / 0 figyelmeztetés**.
- **Tesztkészlet:** `flutter test` → **222/222 átment** (`0` hiba).
- **Erőforrás-kezelés:** 0 kezeletlen `StreamSubscription`, `Timer` vagy `addListener` szivárgás; a dialógus-kontrollerek `dispose()`-olva vannak.
- **Fő megállapítás:** A core logika, az MPC szinkron és a JSON/skin validáció stabil, viszont a **mobil UI/UX rétegben több azonnali, szemmel látható ergonómiai hiba (P0)** és **design-rendszer inkonzisztencia (P1)** van, amelyek miatt telefonon „darabosnak” vagy „összetákoltnak” érződik a használat.

---

## 2. P0 — Kritikus mobil UI/UX hibák (azonnal javítandó)

### 2.1. Keresőmező kiscrollozódik a képernyőről (`CataloguePanel`)
- **Helye:** [app/lib/catalogue_panel.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/catalogue_panel.dart#L262-L390)
- **Jelenség:** A `Search elements` `TextField` közvetlenül a `ListView.builder` legelső elemeként (`rows[0]`) van berakva. Amint a felhasználó lefelé görget az elemek között, a keresőmező eltűnik a képernyő tetején.
- **Megoldás:** A keresősávot (`TextField`) fixen rögzíteni kell a `Column` tetején a `ListView.builder` fölé (ahogy a [component_library.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/component_library.dart#L207) és a [layers_list.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/navigator/layers_list.dart#L320) már csinálja), az `Expanded` pedig csak a listát tekerje.

### 2.2. Natív `DraggableScrollableSheet` figyelmen kívül hagyja a belső `ScrollController`-t (`MobilePanels`)
- **Helye:** [app/lib/mobile_panels.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/mobile_panels.dart#L150-L156)
- **Jelenség:** A `DraggableScrollableSheet` `builder: (_, _) => ...` eldobja a saját `scrollController`-ét, miközben az `Inspector` (`SingleChildScrollView`) és a `NavigatorPanel` saját külön belső görgetőt használ. Emiatt lefelé görgetéskor a belső tartalom és maga a bottom sheet egymással versenyez (akadozik a húzás / lecsúszik a sheet).
- **Megoldás:** A `DraggableScrollableSheet` `scrollController`-ét át kell adni a belső `SingleChildScrollView` / `ListView` számára (pl. opcionális `ScrollController? scrollController` paraméterrel az `Inspector` és `NavigatorPanel` widgetekben), hogy a Flutter natív sheet-fizikája egységesen kezelje a görgetést és a lehúzást.

### 2.3. `openPlaceSheet` natív sheet görgetés ütközés (`main.dart` / `PlacePanel`)
- **Helye:** [app/lib/main.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/main.dart#L543-L559) és [app/lib/place_panel.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/place_panel.dart#L397)
- **Jelenség:** A `PlacePanel` egy `SingleChildScrollView`, amely egy korlátlan magasságú `showModalBottomSheet`-ben nyílik meg, `DraggableScrollableSheet` és `showDragHandle: true` nélkül. Lefelé húzva/tekerve az egész sheet csúszik le, és billentyűzetnyitáskor szűk a hely.
- **Megoldás:** Egységesíteni a `MobilePanels`-hez: `showDragHandle: true`, `DraggableScrollableSheet`, és a `scrollController` átadása a `PlacePanel`-nek.

### 2.4. `StudioModal` világos módú iOS státuszsáv-hiba (`useSafeArea` + fekete sáv)
- **Helye:** [app/lib/widgets/studio_chrome.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/widgets/studio_chrome.dart#L267-L273) és a 99 `showDialog(...)` hívás (`useSafeArea: true` alapértelmezéssel).
- **Jelenség:** Mobilon (`narrow < 600`) a `StudioModal` `Dialog.fullscreen`-t használ `SafeArea`-val, de a mögötte lévő `showDialog` alapértelmezetten `useSafeArea: true`-val fut — emiatt világos módban a képernyő legfelső (notch/Dynamic Island) sávja fekete marad, miközben az iOS óra/ikonok is feketék rajta (olvashatatlan felső sáv).
- **Megoldás:** A `StudioModal`-t nyitó modal-helperben (vagy `StudioModal`-ban `Scaffold` / teljes hátterű `ColoredBox` + `useSafeArea: false` a `showDialog`-nál, és belső `SafeArea(bottom: false)`/`MediaQuery.padding.top` kezeléssel) biztosítani kell, hogy a teljes képernyő háttere `tokens.surface1` legyen a státuszsáv alatt is.

### 2.5. Két maradék nem-natív mobil alsó panel (`WorkspaceAgentDock` & `Diagnostics`)
- **Helye:**
  - [app/lib/widgets/workspace_agent_dock.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/widgets/workspace_agent_dock.dart#L112-L152) (`AnimatedPositioned` alulról felúszó AI chat)
  - [app/lib/main.dart](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/main.dart#L738-L746) (`Diagnostics` fix `Positioned(bottom: 0)` sáv, ami mobilon rálóg az alsó Tool Islandre)
- **Megoldás:** Mobilon mindkettőt natív `showModalBottomSheet`-be érdemes tenni (vagy a `Diagnostics` panelt legalább `bottom: phone ? 68 : 0`-ra emelni).

---

## 3. P1 — Design-rendszer egységesség & Nyelvi tisztaság

### 3.1. 44 megmaradt régi `AlertDialog` / `SimpleDialog`
Bár 17 fő dialógus már `StudioModal`-ra került, **44** régi Material `AlertDialog` / `SimpleDialog` maradt az alábbi bontásban:
- `app/lib/mpc/lan_dialog.dart` (7 db megerősítő/kulcs/fingerprint dialógus)
- `app/lib/widgets/workspace_file_actions.dart` (4 db)
- `app/lib/navigator_panel.dart` (4 db)
- `app/lib/qlink_panel.dart` (3 db)
- `app/lib/inspector_panel.dart` (3 db)
- `app/lib/inspector/inspector_dialogs.dart` (3 db)
- `app/lib/features/ai/ai_chat_actions.dart` (3 db)
- `app/lib/widgets/studio_settings_dialog.dart` (2 db)
- `app/lib/foreign_gpu.dart` (2 db)
- `app/lib/ai_assistant.dart` (2 db)
- További 1-1 db: `workspace_dialogs.dart`, `connections_dialog.dart`, `project_export_dialog.dart`, `main.dart`, `batch_inspector.dart`, `generic_inspector.dart`, `generic_dashboard.dart`, `ai_design_team.dart`, `ai_chat_ui.dart`, `ai_budget_helpers.dart`, `agent_dictation.dart`.

### 3.2. Fix hex színek `StudioTokens` helyett
- **79** helyen szerepel kézzel beírt `Colors.white` / `Colors.black` / `Color(0x...)` a `studio_theme.dart` és `canvas/` mappákon kívül.
- Ezeket fokozatosan érdemes `context.studio` tokenekre (`tokens.textPrimary`, `tokens.surface2`, `tokens.borderSubtle`, `tokens.accent`, stb.) cserélni.

### 3.3. Vegyes magyar szövegek az angol felületben
Néhány helyen még magyar UI felirat maradt az angol appban:
- [app/lib/inspector_panel.dart:459](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/inspector_panel.dart#L459): `'Lista elrejtése'` / `'Lista elemek megjelenítése'`
- [app/lib/canvas.dart:518](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/canvas.dart#L518): `'Lista elemek megjelenítése'`
- [app/lib/choice_lists.dart:162,197](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/choice_lists.dart#L162): `'Új lista'`

### 3.4. Széttartó reszponzív töréspontok & halott kód
- **Töréspontok:** 4 különböző szélességi határ él párhuzamosan (`< 600` a `StudioModal`-ban és `ProjectsScreen`-ben, `< 670` a `main.dart` és `WorkspaceAgentDock` nézetben, `< 830` és `< 1160` a tablet/menü nézetben). Érdemes központosítani a `StudioTokens` vagy egy `StudioBreakpoints` segéd alá.
- **Halott widget:** A `StudioSheetChrome` ([app/lib/widgets/studio_chrome.dart:112](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/widgets/studio_chrome.dart#L112)) már sehol nincs használva a `MobilePanels` natívra cserélése óta — törölhető.

---

## 4. P2 — Kereshető popupok & Naplózási megfigyelhetőség

### 4.1. Keresős dialógusok összehasonlítása
- **Jól működik (fix kereső + görgethető lista):** `_PluginPickerModal` (`lan_dialog.dart`), `LayersList` (`layers_list.dart`), `ComponentLibrary` (`component_library.dart`), `InspectorDialogs` paraméterválasztó (`inspector_dialogs.dart`).
- **Figyelni kell rá:**
  - `CataloguePanel` (`catalogue_panel.dart`) — P0-ként javítandó (a kereső most elscrollozódik).
  - `_PluginPickerModal` (`lan_dialog.dart:1190`): mobilon `autofocus: widget.targets.length > 8` esetén a billentyűzet rögtön felugrik nyitáskor, ami eltakarja a lista alsó felét; érdemes `padding: EdgeInsets.only(bottom: MediaQuery.viewInsetsOf(context).bottom)` vagy desktop-only `autofocus`-t adni neki.

### 4.2. Maradék csendes `catch (_)` ágak
Főleg a [document.dart:172,549](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/document.dart#L172), [document_edits.dart:561](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/document_edits.dart#L561) és [agent_dictation.dart:97,132,166](file:///Users/szabi/Documents/Projects/Safian/Akai/TUISkinDeck/app/lib/agent_dictation.dart#L97) fájlokban érdemes `StudioLog.warn`-nal naplózni a hibákat.

---

## 5. P3 — Architektúra & Karbantarthatóság

1. **Három párhuzamos állapotkezelő rendszer:** A kódbázis egyszerre használ `ChangeNotifier`-t (`StudioDocument`), `flutter_riverpod`-ot (`document_providers.dart`) és `flutter_bloc`/`Cubit`-ot (`BusyCubit`, `UiEffectCubit`, `LanSessionCubit`, `MpcSessionCubit`, `WorkspaceLayoutCubit`, `ProjectLibraryCubit`). Hosszabb távon érdemes egységesíteni.
2. **1000+ soros „monolit” fájlok:**
   - `app/lib/core/skin_edits.dart` (1544 sor)
   - `app/lib/mpc/lan_dialog.dart` (1259 sor)
   - `app/lib/features/ai/ai_chat_actions.dart` (1252 sor)
   - `app/lib/widgets/connections_dialog.dart` (1236 sor)
   - `app/lib/mpc/lan_device.dart` (1080 sor)
   - `app/lib/projects.dart` (1072 sor)

---

## 6. Javasolt javítási ütemterv (hullámokra bontva)

| Hullám | Fókusz | Érintett fájlok |
|---|---|---|
| **1. hullám (P0 — Mobil UX)** | Fix keresősáv, natív `ScrollController` átadás a `DraggableScrollableSheet`-nek, `openPlaceSheet` natív sheet fix, `StudioModal` világos módú státuszsáv, `Diagnostics` / `AgentDock` mobil sheet | `catalogue_panel.dart`, `mobile_panels.dart`, `inspector_panel.dart`, `navigator_panel.dart`, `place_panel.dart`, `main.dart`, `studio_chrome.dart`, `workspace_agent_dock.dart` |
| **2. hullám (P1 — Egységesítés)** | Magyar szövegek angolra (`inspector_panel.dart`, `canvas.dart`, `choice_lists.dart`), `StudioSheetChrome` törlése, maradék fontosabb `AlertDialog`-ok átírása `StudioModal`-ra | `inspector_panel.dart`, `canvas.dart`, `choice_lists.dart`, `studio_chrome.dart`, `lan_dialog.dart`, `workspace_file_actions.dart`, `navigator_panel.dart` |
| **3. hullám (P2/P3 — Minőség)** | `_PluginPickerModal` billentyűzet/scroll finomítás, maradék `catch (_)` naplózás, 1000+ soros fájlok bontása | `lan_dialog.dart`, `document.dart`, `agent_dictation.dart`, `skin_edits.dart` |
