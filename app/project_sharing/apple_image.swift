// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import ImagePlayground

@MainActor
final class StudioAppleImage {
  static let shared = StudioAppleImage()

  func configure(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(
      name: "org.synthyboy.skin_studio/apple_image", binaryMessenger: messenger)
    channel.setMethodCallHandler { call, result in
      Task { @MainActor in
        if #available(iOS 18.1, *) {
          StudioImagePlayground.shared.handle(call, result)
        } else {
          result(call.method == "available" ? false : FlutterMethodNotImplemented)
        }
      }
    }
  }
}

@available(iOS 18.1, *)
@MainActor
private final class StudioImagePlayground: NSObject, ImagePlaygroundViewController.Delegate {
  static let shared = StudioImagePlayground()
  private var pending: FlutterResult?

  func handle(_ call: FlutterMethodCall, _ result: @escaping FlutterResult) {
    if call.method == "available" {
      result(ImagePlaygroundViewController.isAvailable)
      return
    }
    guard call.method == "generate" else { result(FlutterMethodNotImplemented); return }
    guard ImagePlaygroundViewController.isAvailable, pending == nil,
          let prompt = call.arguments as? String, !prompt.isEmpty,
          let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene })
            .first(where: { $0.activationState == .foregroundActive }),
          var presenter = scene.keyWindow?.rootViewController else {
      result(FlutterError(code: "unavailable", message: "Image Playground is unavailable.", details: nil))
      return
    }
    while let next = presenter.presentedViewController { presenter = next }
    let generator = ImagePlaygroundViewController()
    generator.concepts = [.extracted(from: prompt, title: "MPC skin artwork")]
    generator.delegate = self
    generator.isModalInPresentation = true
    pending = result
    presenter.present(generator, animated: true)
  }

  func imagePlaygroundViewController(
    _ controller: ImagePlaygroundViewController, didCreateImageAt url: URL
  ) {
    do {
      let size = try url.resourceValues(forKeys: [.fileSizeKey]).fileSize ?? 0
      guard size > 0, size <= 16 * 1024 * 1024 else { throw CocoaError(.fileReadTooLarge) }
      finish(controller, FlutterStandardTypedData(bytes: try Data(contentsOf: url)))
    } catch {
      finish(controller, FlutterError(code: "image", message: "Could not read the generated image.", details: nil))
    }
  }

  func imagePlaygroundViewControllerDidCancel(_ controller: ImagePlaygroundViewController) {
    finish(controller, nil)
  }

  private func finish(_ controller: ImagePlaygroundViewController, _ value: Any?) {
    let result = pending
    pending = nil
    controller.dismiss(animated: true) { result?(value) }
  }
}
