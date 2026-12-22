# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Versioned JSON-lines interface for the desktop editor's offline tools."""
import argparse
import contextlib
import json
from pathlib import Path
import sys
import zipfile

from skin_json import ROOT, get, read
from skin_layout import compile_layout, split, NATIVE, screen_paths
import reference_archive
import skin_document as document
import skin_package
import skin_projects
import skin_ai_context
import skin_ai_draft
import skin_screens
import skin_gpu_preview
import skin_foreign_gpu
import skin_audit
import skin_generic
import skin_artwork
import tempfile
import subprocess

VERSION = 1


def catalogue():
    native = ROOT / "components/native"
    order = json.loads((native / "catalog-order.json").read_text(encoding="utf-8"))
    items = []
    for entry in native.glob("*/catalog.json"):
        meta = json.loads(entry.read_text(encoding="utf-8"))
        if meta.get("approved"):
            items.append({"id": entry.parent.name, "metadata": meta,
                          "imageDirectory": str(entry.parent / "img")})
    first, last = order["first"], order["last"]
    def rank(item):
        name = item["id"]
        if name in first:
            return (0, first.index(name), name)
        if name in last:
            return (2, last.index(name), name)
        return (1, item["metadata"]["order"], name)
    return sorted(items, key=rank)


def inspect(source):
    root = Path(source)
    rev = document.revision(root)
    native = document.layout_format(root) == "native"
    if native:
        tabs = get(get(read(root / NATIVE[0]), "pageData"), "tabs")
        screens = [{"name": get(t, "tabName"), "tab": int(get(t, "fnKeyIndex")),
                    "screen": int(get(t, "fnKeySubIndex"))} for t in tabs]
    else:
        screens = [{"name": get(get(read(path), "tui"), "tabName"),
                    "tab": tab, "screen": index, "source": path.relative_to(root).as_posix()}
                   for tab, index, path in screen_paths(root)]
    if document.revision(root) != rev:
        raise ValueError("Document changed while inspecting")
    return {"format": "native" if native else "modular", "screens": screens, "revision": rev}


def validate(source):
    import validate_synthyboy_skin as validator
    findings = validator.check_skin_schema(Path(source))
    return {"scope": "schema-and-semantics", "installable": False,
            "diagnostics": [
                {"severity": "error", "path": path, "message": message}
                for path, message in findings.errors
            ] + [
                {"severity": "warning", "path": path, "message": message, "count": count}
                for message, (count, path) in findings.warnings.items()
            ]}


def draft_validate(source):
    """Editing is free: device-contract findings stay visible as warnings and never block a new screen."""
    report = validate(source)
    return {**report, "diagnostics": [{**item, "severity": "warning"} if item["severity"] == "error" else item for item in report["diagnostics"]]}


def dispatch(method, args):
    generic = args.get('adapter') == 'generic'
    plain = args.get("pluginParameters") == "none"
    document.plain_parameters(plain)
    def ai_registry():
        return skin_ai_context.generic_registry(args['source']) if generic else skin_ai_context.registry(catalogue(), args.get('source'))
    check = skin_generic.editable_report if generic or plain else validate
    if method == "capabilities":
        return {"protocolVersion": VERSION, "operations": list(OPERATIONS)}
    if method == "catalogue":
        return [] if plain else catalogue()
    if method == "aiRegistry":
        return ai_registry()
    if method == "importGpuCatalogue" and generic:
        return skin_foreign_gpu.import_catalogue(args['source'],args['output'],args['revision'],args['directory'])
    if method == "editGpuPlacement" and generic:
        return skin_foreign_gpu.edit_placement(args['source'],args['output'],args['revision'],args['view'],args['screen'],args['rect'])
    if method == "renderGpuPreview":
        return skin_foreign_gpu.render(args) if generic else skin_gpu_preview.render(args)
    if method == "deviceReference":
        import skin_reference
        return {"image": skin_reference.image(args["name"]), "available": skin_reference.available()}
    if method == "gpuPreviewOptions":
        if generic:
            report = skin_generic.editable_report(args['source'])
            return {'views':[v for v in report['gpu'] if v['screen']==args.get('tab')],'revision':report['revision']}
        return skin_gpu_preview.options(args.get('tab'))
    if method == "aiContext":
        return skin_ai_context.generic_context(args["source"], args["query"], args.get("full", False), args.get("start")) if generic else skin_ai_context.context(catalogue(), args["query"], args.get("source"))
    if method == "aiDraft":
        if args['catalogueDigest'] != ai_registry()['digest']:
            raise ValueError('Capability catalogue or document changed')
        result = skin_ai_draft.proposal(args['source'], args['output'], args['revision'], args['batches'], check, generic=generic, preserve_functions=args.get('preserveFunctions') is True)
        return {**result, 'catalogueDigest': args['catalogueDigest']}
    if method == "importParameterCatalogue" and generic:
        return skin_generic.import_catalogue(args['source'],args['output'],args['revision'],args['metadata'])
    if method == "restructurePages":
        if not generic and args['operation'].get('op') not in ('renameScreen', 'removeScreen', 'removeTab'):
            raise ValueError('This page edit needs a generic document')
        return skin_screens.restructure(args['source'],args['output'],args['revision'],args['operation'],generic)
    if method == "createDashboard" and generic:
        return skin_screens.dashboard(args['source'], args['output'], args['revision'], args['name'], args['templates'], check, front=args.get('front',False))
    if method == "assetCatalogue" and generic:
        return skin_artwork.repair_plan(args['source'],include_existing=True)
    if method == "assembleFilmstrip" and generic:
        return skin_artwork.assemble_strip(args['source'],args['revision'],args['path'],args['frames'])
    if method == "fontOptions":
        return document.font_options()
    if method == "repairArtworkPlan" and generic:
        return skin_artwork.repair_plan(args['source'])
    if method == "repairArtwork" and generic:
        return skin_artwork.repair(args['source'],args['output'],args['revision'],args['replacements'])
    if method == "artworkDraft" and generic:
        result = skin_artwork.draft(args['source'], args['output'], args['revision'], args['replacements'])
        return {**result, 'catalogueDigest':ai_registry()['digest']}
    if method == "createScreens":
        generic = args.get('adapter') == 'generic'
        return skin_screens.create(args['source'], args['output'], args['revision'], args['screens'],
                                   skin_generic.editable_report if generic else draft_validate, generic=generic)
    if method == "aiNewScreens":
        if args['catalogueDigest'] != ai_registry()['digest']:
            raise ValueError('Capability catalogue or document changed')
        screens = skin_ai_draft.normalize_screen_placements(args['screens'])
        result = skin_screens.create(args['source'], args['output'], args['revision'], screens, check, generic=generic)
        return {**result, 'batches': screens, 'catalogueDigest': args['catalogueDigest']}
    if method == "inspect":
        return inspect(args["source"])
    if method == "inspectGeneric":
        return skin_generic.inspect(args["source"])
    if method == "openGeneric":
        return skin_generic.editable_report(args["source"])
    if method == "projectList":
        return skin_projects.list_projects(args["store"])
    if method == "projectImport":
        return skin_projects.import_skin(args["source"], args["store"], args.get("name"))
    if method == "projectNew":
        import skin_kit
        return skin_projects.new_project(args["store"], args.get("name"), skin_kit.new_skin)
    if method == "projectSave":
        return skin_projects.save_project(args["source"], args["skin"])
    if method == "projectThemeGet":
        return skin_projects.theme_get(args["skin"])
    if method == "projectThemeSet":
        return skin_projects.theme_set(args["skin"], args["theme"])
    if method == "projectDelete":
        return skin_projects.delete_project(args["store"], args["id"])
    if method == "projectExportFolder":
        return skin_projects.export_folder(args["skin"], args["output"], args.get("plugin"), args.get("skinPath", ""))
    if method == "projectExportZip":
        return skin_projects.export_zip(args["skin"], args["output"])
    if method == "scanArchives":
        return skin_package.scan_archives(args["directory"])
    if method == "inspectArchive":
        return skin_package.inspect_archive(args["archive"])
    if method == "importArchive":
        return skin_package.import_archive(args["archive"], args["output"], args.get("format", "native"))
    if method == "exportArchive":
        return skin_package.export_archive(args["source"], args["output"], args.get("revision"),
                                           args["name"], args["id"], materialized=args.get("materialized", False),
                                           draft=args.get("draft", False))
    if method == "definitionCatalogue":
        return document.definition_catalogue(args["source"])
    if method == "kitCatalogue":
        import skin_kit
        return skin_kit.catalogue()
    if method == "studioReference":
        return {"source": str(document.build_studio_reference())}
    if method == "blankSkin":
        import skin_kit
        return skin_kit.new_skin(args["output"])
    if method == "componentFactory":
        return document.instance_factory(args["source"], generic=args.get('adapter') == 'generic')
    if method == "renderPalette":
        renderer = Path(__file__).with_name("render_palette.py")
        result = subprocess.run([sys.executable, str(renderer), args["source"], args["output"], args["revision"]],
                                capture_output=True, text=True, timeout=80)
        if result.returncode:
            raise ValueError(result.stderr[-4000:] or result.stdout[-4000:] or "Palette render failed")
        report = json.loads((Path(args["output"]) / "render-report.json").read_text(encoding="utf-8"))
        return {"output": args["output"], "report": report}
    if method == "exportPalette":
        if document.revision(args["source"]) != args["revision"]:
            raise ValueError("Stale palette revision")
        document.skin_palette.export(args["source"], args["output"])
        return {"output": args["output"]}
    if method == "colourRoles" and plain:
        return {}
    if method == "colourRoles":
        return json.loads((ROOT / "components/colors.json").read_text(encoding="utf-8"))["colors"]
    if method == "resolveParameters":
        return document.resolve_parameters(args)
    if method == "auditLayout":
        return skin_audit.audit(args["source"],args["revision"],args["tab"],args["screen"],generic)
    if method == "renderProjection":
        result=document.project(args["source"], args["tab"], args["screen"], generic=generic)
        if not generic:
            result['fixtureRegions']=skin_gpu_preview.regions(result['name'])
        return result
    if method == "exportDocument":
        return document.export_document(args["source"], args["output"], args["revision"], args.get("format", "source"), generic=args.get('adapter') == 'generic')
    if method == "applyEdits":
        return document.apply_edits(args["source"], args["output"], args["revision"],
                                    args["tab"], args["screen"], args["edits"], generic=args.get('adapter') == 'generic')
    if method == "split":
        split(args["source"], args["output"])
    elif method == "compile":
        compile_layout(args["source"], args["output"], args.get("format", "auto"))
    elif method == "validate":
        if args.get('adapter') == 'generic':
            return skin_generic.inspect(args['source'])
        source = Path(args["source"])
        rev = document.revision(source)
        if document.layout_format(source) == "modular":
            with tempfile.TemporaryDirectory() as tmp:
                native = Path(tmp) / "native"
                compile_layout(source, native)
                result = check(native)
        else:
            result = check(source)
        if document.revision(source) != rev:
            raise ValueError("Document changed during validation")
        result["revision"] = rev
        return result
    elif method == "verify":
        return reference_archive.verify(args["archive"])
    elif method == "pack":
        reference_archive.pack(argparse.Namespace(
            root=args["root"], output=args["output"], id=args["id"],
            name=args["name"], commit=args["commit"],
            reference=args.get("reference"), layout=args.get("layout"),
            list_container=args.get("listContainer", "popup")))
    else:
        raise ValueError("Unsupported operation")
    return {"output": args["output"]}


OPERATIONS = ("capabilities", "catalogue", "aiRegistry", "aiContext", "aiDraft", "createDashboard", "restructurePages", "importParameterCatalogue", "artworkDraft", "assetCatalogue", "assembleFilmstrip", "fontOptions", "repairArtworkPlan", "repairArtwork", "createScreens", "aiNewScreens", "renderGpuPreview", "importGpuCatalogue", "editGpuPlacement", "gpuPreviewOptions", "deviceReference", "inspect", "inspectGeneric", "openGeneric", "split", "compile",
              "validate", "verify", "pack", "resolveParameters",
              "renderProjection", "auditLayout", "applyEdits", "exportDocument", "componentFactory", "colourRoles", "exportPalette", "renderPalette", "inspectArchive", "importArchive", "exportArchive", "blankSkin", "studioReference", "kitCatalogue", "definitionCatalogue", "projectList", "projectImport", "projectNew", "projectDelete", "projectThemeGet", "projectThemeSet", "projectSave", "projectExportFolder", "projectExportZip", "scanArchives")


def respond(request):
    response = {"protocolVersion": VERSION, "id": request.get("id")}
    try:
        if request.get("protocolVersion") != VERSION:
            raise ValueError("Unsupported protocol version")
        with contextlib.redirect_stdout(sys.stderr):
            response["result"] = dispatch(request["method"], request.get("args", {}))
        json.dumps(response["result"], allow_nan=False)
        response["status"] = "ok"
    except (ValueError, OSError, KeyError, TypeError, AttributeError, RuntimeError, subprocess.TimeoutExpired, zipfile.BadZipFile) as exc:
        response.pop("result", None)
        response.update(status="error", error=str(exc))
    return response


def main():
    argparse.ArgumentParser(description=__doc__).parse_args()
    for line in sys.stdin:
        try:
            request = json.loads(line)
            if not isinstance(request, dict):
                raise ValueError("Expected request object")
            response = respond(request)
        except ValueError as exc:
            response = {"protocolVersion": VERSION, "id": None, "status": "error", "error": str(exc)}
        print(json.dumps(response, ensure_ascii=True), flush=True)


if __name__ == "__main__":
    main()
