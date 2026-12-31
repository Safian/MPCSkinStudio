// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
// File Commander host bridge: audio editor discovery, "Open With" and audio preview.
import AVFoundation
#if os(macOS)

final class StudioCommanderBridge: NSObject {
  static let shared = StudioCommanderBridge()
  private var player: AVAudioPlayer?
  private var playerPath: String?

  func configure(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "tuiskindeck/commander", binaryMessenger: messenger)
    channel.setMethodCallHandler { [weak self] call, result in
      self?.handle(call, result)
    }
  }

  private func appEntry(name: String, url: URL, subtitle: String? = nil, akai: Bool = false,
                        trimmer: Bool = false) -> [String: Any] {
    var entry: [String: Any] = ["name": name, "path": url.path, "isAkaiMpc": akai, "isBuiltInTrimmer": trimmer]
    if let subtitle = subtitle { entry["subtitle"] = subtitle }
    return entry
  }

  private func listEditors() -> [[String: Any]] {
    var found = [[String: Any]]()
    var seen = Set<String>()
    func add(_ entry: [String: Any]) {
      guard let path = entry["path"] as? String, !seen.contains(path) else { return }
      seen.insert(path)
      found.append(entry)
    }
    let fm = FileManager.default
    let ws = NSWorkspace.shared
    // 1. Akai MPC desktop software.
    for id in ["com.akaipro.mpc", "com.akaipro.mpcbeats", "com.inmusicbrands.mpc", "com.akaipro.MPC"] {
      if let url = ws.urlForApplication(withBundleIdentifier: id) {
        add(appEntry(name: url.deletingPathExtension().lastPathComponent, url: url,
                     subtitle: "Akai MPC software", akai: true))
      }
    }
    for path in ["/Applications/MPC.app", "/Applications/MPC 3.app", "/Applications/MPC Beats.app",
                 "/Applications/Akai Pro/MPC.app"] where fm.fileExists(atPath: path) {
      let url = URL(fileURLWithPath: path)
      add(appEntry(name: url.deletingPathExtension().lastPathComponent, url: url,
                   subtitle: "Akai MPC software", akai: true))
    }
    // 2. QuickTime Player: built into macOS, Edit > Trim cuts audio.
    for path in ["/System/Applications/QuickTime Player.app", "/Applications/QuickTime Player.app"]
    where fm.fileExists(atPath: path) {
      add(appEntry(name: "QuickTime Player", url: URL(fileURLWithPath: path),
                   subtitle: "Built-in macOS trimmer", trimmer: true))
      break
    }
    // 3. Other audio editors, when installed.
    let others = ["GarageBand", "Logic Pro", "Logic Pro X", "ocenaudio", "Audacity", "WaveLab", "TwistedWave",
                  "Amadeus Pro", "Fission", "REAPER", "Ableton Live 12 Suite", "Ableton Live 12 Standard",
                  "Ableton Live 11 Suite", "Ableton Live 11 Standard"]
    for name in others {
      for dir in ["/Applications", "/System/Applications"] {
        let path = "\(dir)/\(name).app"
        if fm.fileExists(atPath: path) { add(appEntry(name: name, url: URL(fileURLWithPath: path))) }
      }
    }
    if let apps = try? fm.contentsOfDirectory(atPath: "/Applications") {
      for app in apps.sorted() where app.hasSuffix(".app") && app.lowercased().contains("izotope rx") {
        add(appEntry(name: String(app.dropLast(4)), url: URL(fileURLWithPath: "/Applications/\(app)")))
      }
    }
    return found
  }

  private func chooseApplication(_ result: @escaping FlutterResult) {
    let panel = NSOpenPanel()
    panel.directoryURL = URL(fileURLWithPath: "/Applications")
    panel.canChooseFiles = true
    panel.canChooseDirectories = false
    panel.allowsMultipleSelection = false
    panel.message = "Choose the application that should open files from the MPC"
    if #available(macOS 11.0, *) {
      panel.allowedContentTypes = [.application]
    } else {
      panel.allowedFileTypes = ["app"]
    }
    panel.begin { response in
      guard response == .OK, let url = panel.url else { result(nil); return }
      result(["name": url.deletingPathExtension().lastPathComponent, "path": url.path])
    }
  }

  private func openFile(_ path: String, app: String?, _ result: @escaping FlutterResult) {
    let url = URL(fileURLWithPath: path)
    if let app = app {
      let config = NSWorkspace.OpenConfiguration()
      config.activates = true
      NSWorkspace.shared.open([url], withApplicationAt: URL(fileURLWithPath: app), configuration: config) { _, error in
        DispatchQueue.main.async {
          if let error = error {
            result(FlutterError(code: "open_failed", message: error.localizedDescription, details: nil))
          } else {
            result(true)
          }
        }
      }
    } else {
      result(NSWorkspace.shared.open(url))
    }
  }

  private func state() -> [String: Any] {
    guard let player = player else {
      return ["playing": false, "positionMs": 0, "durationMs": 0]
    }
    var map: [String: Any] = [
      "playing": player.isPlaying,
      "positionMs": Int(player.currentTime * 1000),
      "durationMs": Int(player.duration * 1000),
    ]
    if let path = playerPath { map["filePath"] = path }
    return map
  }

  private func handle(_ call: FlutterMethodCall, _ result: @escaping FlutterResult) {
    let args = call.arguments as? [String: Any] ?? [:]
    switch call.method {
    case "listAudioEditors":
      result(listEditors())
    case "chooseApplication":
      chooseApplication(result)
    case "openFileWithApp":
      guard let path = args["filePath"] as? String else { result(false); return }
      openFile(path, app: args["appPath"] as? String, result)
    case "revealInFinder":
      if let path = args["filePath"] as? String {
        NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: path)])
      }
      result(true)
    case "audioPlay":
      guard let path = args["filePath"] as? String else { result(nil); return }
      do {
        player?.stop()
        let next = try AVAudioPlayer(contentsOf: URL(fileURLWithPath: path))
        next.prepareToPlay()
        next.play()
        player = next
        playerPath = path
        result(["durationMs": Int(next.duration * 1000)])
      } catch {
        player = nil
        result(FlutterError(code: "audio_failed",
                            message: "This audio format cannot be previewed on this Mac.", details: nil))
      }
    case "audioPause":
      player?.pause(); result(nil)
    case "audioResume":
      player?.play(); result(nil)
    case "audioStop":
      player?.stop(); player = nil; playerPath = nil; result(nil)
    case "audioSeek":
      if let ms = args["positionMs"] as? Int { player?.currentTime = Double(ms) / 1000.0 }
      result(nil)
    case "audioState":
      result(state())
    default:
      result(FlutterMethodNotImplemented)
    }
  }
}
#elseif os(iOS)

final class StudioCommanderBridge: NSObject {
  static let shared = StudioCommanderBridge()
  private var player: AVAudioPlayer?
  private var playerPath: String?

  func configure(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "tuiskindeck/commander", binaryMessenger: messenger)
    channel.setMethodCallHandler { [weak self] call, result in
      self?.handle(call, result)
    }
  }

  private func state() -> [String: Any] {
    guard let player = player else { return ["playing": false, "positionMs": 0, "durationMs": 0] }
    var map: [String: Any] = [
      "playing": player.isPlaying,
      "positionMs": Int(player.currentTime * 1000),
      "durationMs": Int(player.duration * 1000),
    ]
    if let path = playerPath { map["filePath"] = path }
    return map
  }

  private func handle(_ call: FlutterMethodCall, _ result: @escaping FlutterResult) {
    let args = call.arguments as? [String: Any] ?? [:]
    switch call.method {
    case "listAudioEditors":
      result([[String: Any]]())
    case "chooseApplication":
      result(nil)
    case "openFileWithApp", "revealInFinder":
      result(false)
    case "audioPlay":
      guard let path = args["filePath"] as? String else { result(nil); return }
      do {
        try AVAudioSession.sharedInstance().setCategory(.playback)
        try AVAudioSession.sharedInstance().setActive(true)
        player?.stop()
        let next = try AVAudioPlayer(contentsOf: URL(fileURLWithPath: path))
        next.prepareToPlay()
        next.play()
        player = next
        playerPath = path
        result(["durationMs": Int(next.duration * 1000)])
      } catch {
        player = nil
        result(FlutterError(code: "audio_failed",
                            message: "This audio format cannot be previewed on this device.", details: nil))
      }
    case "audioPause":
      player?.pause(); result(nil)
    case "audioResume":
      player?.play(); result(nil)
    case "audioStop":
      player?.stop(); player = nil; playerPath = nil; result(nil)
    case "audioSeek":
      if let ms = args["positionMs"] as? Int { player?.currentTime = Double(ms) / 1000.0 }
      result(nil)
    case "audioState":
      result(state())
    default:
      result(FlutterMethodNotImplemented)
    }
  }
}
#endif
