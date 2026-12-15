// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'tool_bridge.dart';

/// A hard request/output reservation budget, not a fabricated monetary quote.
class AiBudget {
  int maxRequests=20,maxOutputTokens=48000,maxImages=8;
  int requests=0,outputTokens=0,images=0;
  final Set<String> allowedModels={};
  void reserve(String model,{int tokens=0,bool image=false}){
    if(allowedModels.isNotEmpty&&!allowedModels.contains(model))throw const BridgeException('Model is not in the allowlist.');
    if(requests>=maxRequests||outputTokens+tokens>maxOutputTokens||images+(image?1:0)>maxImages){
      throw const BridgeException('AI request budget exhausted.');
    }
    requests++;outputTokens+=tokens;if(image)images++;
  }
}

/// Explicitly saved settings and keys live in the platform credential store.
class AiSettings {
  static const storage = FlutterSecureStorage(
    mOptions: MacOsOptions(useDataProtectionKeyChain: false),
  );
  static const slot='synthyboy.skinstudio.provider-profile.v2';
  static Future<void> save(Json value)=>storage.write(key:slot,value:jsonEncode(value));
  static Future<Json?> load()async{
    final raw=await storage.read(key:slot);
    return raw==null?null:jsonDecode(raw) as Json;
  }
  static Future<void> saveCloudKey(String provider,String key)async{
    if(key.trim().isEmpty)throw const BridgeException('Enter an API key first.');
    final profile=await load()??{'cloud':provider};
    final keys=(profile['cloudKeys'] as Json? ?? {});
    profile['cloudKeys']={...keys,provider:key.trim()};
    await save(profile);
  }
  static Future<void> clear()=>storage.delete(key:slot);
}
