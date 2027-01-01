#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Configure ZIP document handlers in generated Flutter runners."""

from pathlib import Path
import plistlib
import re
import sys

SOURCE = Path(__file__).resolve().parent / "project_sharing"
MARKER = "// Studio project sharing"
MIME = ('application/zip', 'application/x-zip-compressed')
SKIN_TYPE = 'org.synthyboy.skin'


def _register_documents(runner, *, ios):
    info = runner / 'Info.plist'
    if not info.is_file():
        return
    config = plistlib.loads(info.read_bytes())
    documents = config.setdefault('CFBundleDocumentTypes', [])
    row = next((item for item in documents if item.get('CFBundleTypeName') == 'MPC skin project'), None)
    if row is None:
        row = {'CFBundleTypeName': 'MPC skin project', 'CFBundleTypeRole': 'Editor',
               'LSHandlerRank': 'Alternate'}
        documents.append(row)
    row['LSItemContentTypes'] = ['public.zip-archive']
    if 'UTImportedTypeDeclarations' in config:
        types = config['UTImportedTypeDeclarations']
        config['UTImportedTypeDeclarations'] = [
            row for row in types if row.get('UTTypeIdentifier') != SKIN_TYPE
        ]
        if not config['UTImportedTypeDeclarations']:
            del config['UTImportedTypeDeclarations']
    if ios:
        config['LSSupportsOpeningDocumentsInPlace'] = True
    payload = plistlib.dumps(config, sort_keys=False)
    if payload != info.read_bytes():
        info.write_bytes(payload)

def _install_inbox(path, text, *, ios=False):
    marker = '// Generated Studio project inbox implementation'
    # Accept an earlier registration that used the source notice as a marker.
    old = '// Copyright (C) 2026 Safian Szabolcs\n// SPDX-License-Identifier: AGPL-3.0-or-later'
    if '// Included in the generated SceneDelegate.swift' in text and marker not in text:
        text = text.split(old, 1)[0]
    content = text.split(marker, 1)[0].rstrip()
    new = content + '\n\n' + marker + '\n' + (SOURCE / 'ios.swift').read_text(encoding='utf-8')
    new += '\n' + (SOURCE / 'issue_screenshot.swift').read_text(encoding='utf-8')
    new += '\n' + (SOURCE / 'commander.swift').read_text(encoding='utf-8')
    if ios:
        for extension in ('apple_image.swift', 'apple_agent.swift', 'ios_folder_import.swift'):
            new += '\n' + (SOURCE / extension).read_text(encoding='utf-8')
    if new != path.read_text(encoding='utf-8'):
        path.write_text(new, encoding='utf-8')


def _ios(root):
    runner = root / 'ios/Runner'
    if not (runner / 'Info.plist').is_file():
        return
    _register_documents(runner, ios=True)
    delegate = runner / 'AppDelegate.swift'
    text = delegate.read_text(encoding='utf-8')
    anchor = '    GeneratedPluginRegistrant.register(with: engineBridge.pluginRegistry)'
    if MARKER not in text:
        if text.count(anchor) != 1:
            raise ValueError('Update project sharing for this Flutter AppDelegate template')
        text = text.replace(anchor, anchor + f'\n    {MARKER}\n'
                            + '    StudioProjectInbox.shared.configure(engineBridge.applicationRegistrar.messenger())')
    messenger = 'engineBridge.applicationRegistrar.messenger()'
    inbox = f'    StudioProjectInbox.shared.configure({messenger})'
    screenshot = f'    StudioIssueScreenshot.configure({messenger})'
    if screenshot not in text:
        text = text.replace(inbox, inbox + '\n' + screenshot)
    for service in ('StudioAppleImage', 'StudioAppleAgent', 'StudioProjectFolderPicker',
                    'StudioCommanderBridge'):
        registration = f'    {service}.shared.configure({messenger})'
        if registration not in text:
            text = text.replace(inbox, inbox + '\n' + registration)
    if text != delegate.read_text(encoding='utf-8'):
        delegate.write_text(text, encoding='utf-8')

    scene = runner / 'SceneDelegate.swift'
    text = scene.read_text(encoding='utf-8')
    opening = 'class SceneDelegate: FlutterSceneDelegate {'
    methods = r'''
  // Studio project sharing
  override func scene(_ scene: UIScene, willConnectTo session: UISceneSession,
                      options connectionOptions: UIScene.ConnectionOptions) {
    super.scene(scene, willConnectTo: session, options: connectionOptions)
    for context in connectionOptions.urlContexts { StudioProjectInbox.shared.accept(context.url) }
  }

  override func scene(_ scene: UIScene, openURLContexts contexts: Set<UIOpenURLContext>) {
    super.scene(scene, openURLContexts: contexts)
    for context in contexts { StudioProjectInbox.shared.accept(context.url) }
  }
'''
    if MARKER not in text:
        if text.count(opening) != 1:
            raise ValueError('Update project sharing for this Flutter SceneDelegate template')
        text = text.replace(opening, opening + methods)
    _install_inbox(scene, text, ios=True)


def _macos(root):
    runner = root / 'macos/Runner'
    if not (runner / 'Info.plist').is_file():
        return
    _register_documents(runner, ios=False)
    delegate = runner / 'AppDelegate.swift'
    text = delegate.read_text(encoding='utf-8')
    if MARKER not in text:
        anchor = 'class AppDelegate: FlutterAppDelegate {'
        if text.count(anchor) != 1:
            raise ValueError('Update project sharing for this Flutter macOS AppDelegate template')
        method = """
  // Studio project sharing
  override func application(_ sender: NSApplication, openFiles filenames: [String]) {
    let accepted = filenames.map { StudioProjectInbox.shared.accept(URL(fileURLWithPath: $0)) }
    sender.reply(toOpenOrPrint: accepted.contains(true) ? .success : .failure)
  }
"""
        text = text.replace(anchor, anchor + method)
    _install_inbox(delegate, text)

    window = runner / 'MainFlutterWindow.swift'
    text = window.read_text(encoding='utf-8')
    if MARKER not in text:
        anchor = '    RegisterGeneratedPlugins(registry: flutterViewController)'
        if text.count(anchor) != 1:
            raise ValueError('Update project sharing for this Flutter MainFlutterWindow template')
        text = text.replace(anchor, anchor + f'\n    {MARKER}\n'
                            + '    StudioProjectInbox.shared.configure(flutterViewController.engine.binaryMessenger)')
    inbox = '    StudioProjectInbox.shared.configure(flutterViewController.engine.binaryMessenger)'
    screenshot = '    StudioIssueScreenshot.configure(flutterViewController.engine.binaryMessenger)'
    if screenshot not in text:
        text = text.replace(inbox, inbox + '\n' + screenshot)
    commander = '    StudioCommanderBridge.shared.configure(flutterViewController.engine.binaryMessenger)'
    if commander not in text:
        text = text.replace(screenshot, screenshot + '\n' + commander)
    if 'func performClose' not in text:
        anchor = '    super.awakeFromNib()\n  }\n'
        if text.count(anchor) != 1:
            raise ValueError('Update the close handling for this Flutter MainFlutterWindow template')
        text = text.replace(anchor, anchor + """
  // Closing the only window quits the app. Ask to quit first, so that Flutter can still
  // show a warning about unsynced edits in the window and cancel.
  override func performClose(_ sender: Any?) {
    NSApp.terminate(sender)
  }
""")
    if text != window.read_text(encoding='utf-8'):
        window.write_text(text, encoding='utf-8')


def _android(root):
    directory = root / 'android/app/src/main'
    manifest = directory / 'AndroidManifest.xml'
    if not manifest.is_file():
        return
    original = manifest.read_text(encoding='utf-8')
    text = re.sub(r'^ *<data android:mimeType="application/vnd[.]synthyboy[.]skin"/>\n',
                  '', original, flags=re.M)
    marker = '<!-- Studio project sharing -->'
    if marker not in text:
        if text.count('        </activity>') != 1:
            raise ValueError('Update project sharing for this Flutter AndroidManifest template')
        filters = [marker]
        for action in ('VIEW', 'SEND'):
            filters.extend([
                '<intent-filter>',
                f'    <action android:name="android.intent.action.{action}"/>',
                '    <category android:name="android.intent.category.DEFAULT"/>',
                *(f'    <data android:mimeType="{mime}"/>' for mime in MIME),
                '</intent-filter>',
            ])
        text = text.replace('        </activity>', '\n'.join('            ' + line for line in filters)
                            + '\n        </activity>', 1)
    if text != original:
        manifest.write_text(text, encoding='utf-8')
    runners = list((directory / 'kotlin').rglob('MainActivity.kt'))
    if len(runners) != 1:
        raise ValueError('Update project sharing for this Flutter Android runner')
    runner = runners[0]
    old = runner.read_text(encoding='utf-8')
    package = re.search(r'^package ([\w.]+)$', old, re.M)
    if not package:
        raise ValueError('Cannot find the package declaration of the Android runner')
    new = re.sub(r'^package [\w.]+$', f'package {package.group(1)}',
                 (SOURCE / 'android.kt').read_text(encoding='utf-8'), count=1, flags=re.M)
    if old == new:
        return
    if 'class MainActivity : FlutterActivity()\n' not in old and 'Studio project sharing' not in old:
        raise ValueError('Merge project sharing with the customized Android MainActivity')
    runner.write_text(new, encoding='utf-8')


def configure_project_sharing(root):
    root = Path(root)
    _ios(root)
    _macos(root)
    _android(root)


if __name__ == '__main__':
    configure_project_sharing(Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent)
