// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import AppIntents
import FoundationModels

@MainActor
final class StudioAppleAgent {
  static let shared = StudioAppleAgent()
  private var channel: FlutterMethodChannel?
  private var voiceLabel: (String, Date)?
  private var requests = [String: Task<Void, Never>]()

  func configure(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(
      name: "org.synthyboy.skin_studio/apple_agent", binaryMessenger: messenger)
    self.channel = channel
    channel.setMethodCallHandler { call, result in
      Task { @MainActor in
        self.handle(call, result)
      }
    }
    if #available(iOS 16.0, *) {
      StudioShortcuts.updateAppShortcutParameters()
    }
  }

  func queueLabel(_ text: String) {
    voiceLabel = (text, Date())
    channel?.invokeMethod("voiceLabelReady", arguments: nil)
  }

  private func handle(_ call: FlutterMethodCall, _ result: @escaping FlutterResult) {
    switch call.method {
    case "takeVoiceLabel":
      let label = voiceLabel
      voiceLabel = nil
      result(label.flatMap { Date().timeIntervalSince($0.1) <= 120 ? $0.0 : nil })
    case "modelStatus":
      if #available(iOS 26.0, *) {
        switch SystemLanguageModel.default.availability {
        case .available: result("ready")
        case .unavailable(.deviceNotEligible): result("unsupportedDevice")
        case .unavailable(.appleIntelligenceNotEnabled): result("disabled")
        case .unavailable(.modelNotReady): result("notReady")
        case .unavailable: result("unavailable")
        }
      } else {
        result("unsupportedOS")
      }
    case "cancel":
      if let id = call.arguments as? String { requests[id]?.cancel() }
      result(nil)
    case "chat":
      guard #available(iOS 26.0, *), SystemLanguageModel.default.isAvailable else {
        result(FlutterError(code: "unavailable", message: "Turn on Apple Intelligence and let the local model finish downloading.", details: nil))
        return
      }
      guard let args = call.arguments as? [String: Any],
            let id = args["id"] as? String, requests[id] == nil,
            let instructions = args["instructions"] as? String,
            let prompt = args["prompt"] as? String, !prompt.isEmpty,
            instructions.utf8.count + prompt.utf8.count <= 12000,
            let limit = args["maxTokens"] as? Int else {
        result(FlutterError(code: "request", message: "The local model needs a shorter request.", details: nil))
        return
      }
      requests[id] = Task {
        defer { requests[id] = nil }
        do {
          try Task.checkCancellation()
          let session = LanguageModelSession(model: SystemLanguageModel.default, instructions: instructions)
          let response = try await session.respond(to: prompt, options: GenerationOptions(
            temperature: 0.1, maximumResponseTokens: min(max(limit, 16), 1024)))
          try Task.checkCancellation()
          result(response.content)
        } catch is CancellationError {
          result(FlutterError(code: "cancelled", message: "Request cancelled.", details: nil))
        } catch {
          result(FlutterError(code: "generation", message: "The local model could not answer. Check the Apple Intelligence language or try a shorter request.", details: nil))
        }
      }
    default:
      result(FlutterMethodNotImplemented)
    }
  }
}

@available(iOS 16.0, *)
struct StudioCreateLabelIntent: AppIntent {
  static let title: LocalizedStringResource = "Create Label"
  static let description = IntentDescription("Prepare a native label for approval on the open MPC Editor screen.")
  static let openAppWhenRun = true

  @Parameter(title: "Label text", requestValueDialog: "What should the label say?")
  var label: String

  @MainActor
  func perform() async throws -> some IntentResult & ProvidesDialog {
    let text = label.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !text.isEmpty, text.utf16.count <= 120,
          text.rangeOfCharacter(from: .controlCharacters) == nil else {
      throw $label.needsValueError("Say a short, single-line label.")
    }
    StudioAppleAgent.shared.queueLabel(text)
    return .result(dialog: "Review the label in MPC Editor.")
  }

  static var parameterSummary: some ParameterSummary {
    Summary("Draft a label saying \(\.$label)")
  }
}

@available(iOS 16.0, *)
struct StudioShortcuts: AppShortcutsProvider {
  static var appShortcuts: [AppShortcut] {
    AppShortcut(
      intent: StudioCreateLabelIntent(),
      phrases: ["Create a label in \(.applicationName)", "Draft a label in \(.applicationName)"],
      shortTitle: "Create Label",
      systemImageName: "text.badge.plus"
    )
  }
}
