// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';
import 'package:material_ui/material_ui.dart';
import 'package:file_picker/file_picker.dart';
import 'package:path/path.dart' as p;
import 'document.dart';
import 'image_candidate.dart';
import 'tool_bridge.dart';

class AssetManager extends StatefulWidget {
  const AssetManager({super.key,required this.doc});
  final StudioDocument doc;
  @override
  State<AssetManager> createState()=>_AssetManagerState();
}
class _AssetManagerState extends State<AssetManager>{
  List<Json> slots=[];
  Json? selected;
  Uint8List? candidate;
  String? error;
  String query='';
  bool busy=true;
  late final String revision=widget.doc.inspection!['revision'] as String;
  @override
  void initState(){super.initState();load();}
  Future<void> load() async{
    try{
      final result=await widget.doc.bridge.call('assetCatalogue',{'source':widget.doc.source,'adapter':'generic'}) as Json;
      if(result['revision']!=revision) throw const BridgeException('Asset catalogue changed.');
      if(mounted)setState(()=>slots=(result['slots'] as List).cast<Json>());
    }catch(e){if(mounted)setState(()=>error=e.toString());}
    finally{if(mounted)setState(()=>busy=false);}
  }
  Future<void> choose({bool strip=false}) async{
    final slot=selected!;
    final files=await FilePicker.platform.pickFiles(type:FileType.custom,allowedExtensions:['png','jpeg','jpg','webp'],allowMultiple:strip);
    if(files==null||!mounted)return;
    final paths=files.files.map((f)=>f.path).whereType<String>().toList()..sort((a,b)=>p.basename(a).compareTo(p.basename(b)));
    if(paths.isEmpty)return;
    if(strip){
      final yes=await showDialog<bool>(context:context,builder:(c)=>AlertDialog(title:const Text('Confirm frame order'),
        content:SizedBox(width:400,height:300,child:ListView(children:[for(final f in paths) Text(p.basename(f))])),
        actions:[TextButton(onPressed:()=>Navigator.pop(c,false),child:const Text('Cancel')),FilledButton(onPressed:()=>Navigator.pop(c,true),child:const Text('Assemble'))]));
      if(yes!=true||!mounted)return;
    }
    setState((){busy=true;error=null;});
    try{
      final frames=<String>[];
      Uint8List? image;
      var size=0;
      for(final path in paths){
        final file=File(path);
        if(await file.length()>16*1024*1024)throw const BridgeException('Image exceeds input budget.');
        image=(await normalizeArtwork(await file.readAsBytes())).bytes;
        if(strip){final encoded=base64Encode(image);size+=encoded.length;if(size>64*1024*1024)throw const BridgeException('Frame budget exceeded.');frames.add(encoded);}
      }
      if(strip){
        final result=await widget.doc.bridge.call('assembleFilmstrip',{'source':widget.doc.source,'adapter':'generic',
          'revision':revision,'path':slot['path'],'frames':frames}) as Json;
        image=base64Decode(result['pngBase64'] as String);
      }
      if(mounted)setState(()=>candidate=image);
    }catch(e){if(mounted)setState(()=>error=e.toString());}
    finally{if(mounted)setState(()=>busy=false);}
  }
  Future<void> apply()async{
    if(candidate==null)return;
    setState(()=>busy=true);
    try{
      final draft=await widget.doc.prepareArtwork(revision,[{'path':selected!['path'],'png':base64Encode(candidate!)}]);
      await widget.doc.approveAiDraft(draft);
      if(!mounted)return;
      if(widget.doc.error!=null)throw BridgeException(widget.doc.error!);
      Navigator.pop(context);
    }catch(e){if(mounted)setState((){error=e.toString();busy=false;});}
  }
  @override
  Widget build(BuildContext context)=>AlertDialog(title:const Text('Asset manager'),content:SizedBox(width:820,height:500,child:Column(children:[
    const Text('Referenced foreign PNG slots. Replacement retains dimensions and the original alpha mask. Filmstrip frames must be named in intended order.'),
    TextField(onChanged:(v)=>setState(()=>query=v.toLowerCase()),decoration:const InputDecoration(labelText:'Filter asset or usage')),
    Expanded(child:Row(children:[
      Expanded(child:ListView(children:[for(final slot in slots.where((s)=>s.toString().toLowerCase().contains(query))) ListTile(
        selected:selected==slot,title:Text(slot['path'].toString()),subtitle:Text('${slot['width']} × ${slot['height']} · ${slot['frames']??'static'}'),
        onTap:busy?null:()=>setState((){selected=slot;candidate=null;}))])),
      if(selected!=null) Expanded(child:Column(children:[
        Expanded(child:InteractiveViewer(child:Image.file(File(p.join(widget.doc.projection!['assetRoot'] as String,selected!['path'] as String)),fit:BoxFit.contain))),
        if(candidate!=null) Expanded(child:InteractiveViewer(child:Image.memory(candidate!,fit:BoxFit.contain))),
        Wrap(children:[TextButton(onPressed:busy?null:()=>choose(),child:const Text('Import replacement')),
          if(selected!['frames']!=null)TextButton(onPressed:busy?null:()=>choose(strip:true),child:const Text('Assemble filmstrip'))]),
      ])),
    ])),
    if(busy)const LinearProgressIndicator(),
    if(error!=null)Text(error!),
  ])),actions:[TextButton(onPressed:busy?null:()=>Navigator.pop(context),child:const Text('Close')),
    FilledButton(onPressed:busy||candidate==null?null:apply,child:const Text('Approve replacement'))]);
}
