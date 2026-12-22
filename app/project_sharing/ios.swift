// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

// Included in the generated Apple runners by configure_project_sharing.py.
final class StudioProjectInbox {
  static let shared = StudioProjectInbox()
  private let limit = 256 * 1024 * 1024
  private let work = DispatchQueue(label: "org.synthyboy.skin_studio.project_share")
  private let root = FileManager.default.temporaryDirectory
    .appendingPathComponent("studio-shared-projects", isDirectory: true)
  private var channel: FlutterMethodChannel?
  private var pending = [[String: String]]()
  private var files = [String: URL]()
  private var staging = 0

  private init() {}

  func configure(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "org.synthyboy.skin_studio/project_share",
                                       binaryMessenger: messenger)
    self.channel = channel
    channel.setMethodCallHandler { [weak self] call, result in
      guard let self else { result(nil); return }
      switch call.method {
      case "take":
        result(self.pending.isEmpty ? nil : self.pending.removeFirst())
      case "release":
        if let id = call.arguments as? String, let path = self.files.removeValue(forKey: id) {
          self.work.async { try? FileManager.default.removeItem(at: path.deletingLastPathComponent()) }
        }
        result(nil)
      default:
        result(FlutterMethodNotImplemented)
      }
    }
  }

  @discardableResult func accept(_ url: URL) -> Bool {
    guard url.isFileURL, url.pathExtension.lowercased() == "zip",
          staging + files.count + pending.count < 4 else { return false }
    staging += 1
    let name = url.lastPathComponent
    let id = UUID().uuidString
    let folder = root.appendingPathComponent(id, isDirectory: true)
    let target = folder.appendingPathComponent("archive." + url.pathExtension.lowercased())
    let scoped = url.startAccessingSecurityScopedResource()
    work.async {
      defer { if scoped { url.stopAccessingSecurityScopedResource() } }
      var item = ["id": id, "name": name, "path": target.path]
      do {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let input = try FileHandle(forReadingFrom: url)
        defer { try? input.close() }
        guard FileManager.default.createFile(atPath: target.path, contents: nil) else {
          throw CocoaError(.fileWriteUnknown)
        }
        let output = try FileHandle(forWritingTo: target)
        defer { try? output.close() }
        var size = 0
        while let block = try input.read(upToCount: 65536), !block.isEmpty {
          size += block.count
          guard size <= self.limit else { throw CocoaError(.fileReadTooLarge) }
          try output.write(contentsOf: block)
        }
        guard size > 0 else { throw CocoaError(.fileReadCorruptFile) }
      } catch {
        try? FileManager.default.removeItem(at: folder)
        item = ["error": "Could not read the shared archive. Choose a ZIP up to 256 MB."]
      }
      DispatchQueue.main.async { [item] in
        self.staging -= 1
        if item["path"] != nil { self.files[id] = target }
        self.pending.append(item)
        self.channel?.invokeMethod("available", arguments: nil)
      }
    }
    return true
  }
}
