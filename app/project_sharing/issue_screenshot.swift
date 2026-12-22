// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#if os(iOS)
import Flutter
import UIKit
#elseif os(macOS)
import Cocoa
import FlutterMacOS
#endif

enum StudioIssueScreenshot {
  static func configure(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "studio/issue_screenshot", binaryMessenger: messenger)
    channel.setMethodCallHandler { call, result in
      guard call.method == "copyPng" else {
        result(FlutterMethodNotImplemented)
        return
      }
      guard let png = call.arguments as? FlutterStandardTypedData, !png.data.isEmpty else {
        result(false)
        return
      }
      #if os(iOS)
      UIPasteboard.general.setItems(
        [["public.png": png.data]],
        options: [.localOnly: true, .expirationDate: Date().addingTimeInterval(600)]
      )
      result(true)
      #elseif os(macOS)
      let pasteboard = NSPasteboard.general
      pasteboard.clearContents()
      result(pasteboard.setData(png.data, forType: .png))
      #endif
    }
  }
}
