// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import UniformTypeIdentifiers

@MainActor
final class StudioProjectFolderPicker: NSObject, UIDocumentPickerDelegate, UIAdaptivePresentationControllerDelegate {
  static let shared = StudioProjectFolderPicker()
  private var pending: FlutterResult?
  private weak var activePicker: UIDocumentPickerViewController?
  private var accessedFolders = [String: URL]()

  func configure(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(
      name: "org.synthyboy.skin_studio/project_folder", binaryMessenger: messenger)
    channel.setMethodCallHandler { [weak self] call, result in
      Task { @MainActor in
        guard let self else { result(nil); return }
        switch call.method {
        case "pick":
          self.pick(result)
        case "release":
          if let id = call.arguments as? String {
            self.accessedFolders.removeValue(forKey: id)?.stopAccessingSecurityScopedResource()
          }
          result(nil)
        default:
          result(FlutterMethodNotImplemented)
        }
      }
    }
  }

  private func pick(_ result: @escaping FlutterResult) {
    guard pending == nil,
          let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene })
            .first(where: { $0.activationState == .foregroundActive }),
          var presenter = scene.keyWindow?.rootViewController else {
      result(FlutterError(code: "folder_picker_unavailable",
                          message: "The project folder picker is unavailable.", details: nil))
      return
    }
    while let next = presenter.presentedViewController { presenter = next }

    let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.folder], asCopy: false)
    picker.delegate = self
    picker.presentationController?.delegate = self
    pending = result
    activePicker = picker
    presenter.present(picker, animated: true)
  }

  func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
    guard controller === activePicker, let url = urls.first, url.isFileURL else {
      finish(controller, with: nil)
      return
    }
    let accessed = url.startAccessingSecurityScopedResource()
    var directory: ObjCBool = false
    let path = url.path
    guard FileManager.default.fileExists(atPath: path, isDirectory: &directory), directory.boolValue,
          FileManager.default.isReadableFile(atPath: path) else {
      if accessed { url.stopAccessingSecurityScopedResource() }
      finish(controller, with: FlutterError(code: "folder_unreadable",
                                            message: "Could not read the selected project folder.", details: nil))
      return
    }

    let id = UUID().uuidString
    if accessed { accessedFolders[id] = url }
    finish(controller, with: ["id": id, "path": path])
  }

  func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
    finish(controller, with: nil)
  }

  func presentationControllerDidDismiss(_ presentationController: UIPresentationController) {
    guard let picker = presentationController.presentedViewController as? UIDocumentPickerViewController
    else { return }
    finish(picker, with: nil)
  }

  private func finish(_ controller: UIDocumentPickerViewController, with value: Any?) {
    guard controller === activePicker else { return }
    let result = pending
    pending = nil
    activePicker = nil
    result?(value)
  }
}
