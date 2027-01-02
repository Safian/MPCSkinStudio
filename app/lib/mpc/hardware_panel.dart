import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:flutter/services.dart';

import '../core/lossless_json.dart';
import '../platform/platform_info.dart';
import '../studio_theme.dart';
import 'hardware_controls.dart';
import 'hardware_map.dart';
import 'hardware_phone_deck.dart';
import 'hardware_photo_deck.dart';
import 'hardware_widgets.dart';
import 'lan_device.dart';

/// The MPC's buttons, pads, knobs, data wheel and touch strip around its screen.
class HardwarePanel extends StatefulWidget {
  const HardwarePanel({
    super.key,
    required this.device,
    required this.screen,
    required this.deviceName,
    required this.onClose,
    required this.onFullScreen,
    required this.onActive,
  });

  final MpcLanDevice device;

  /// The MPC's screen, shown among the controls.
  final Widget screen;

  final String deviceName;
  final VoidCallback onClose, onFullScreen;

  /// Told whether the controls work, once that is known.
  final ValueChanged<bool> onActive;

  @override
  State<HardwarePanel> createState() => _HardwarePanelState();
}

class _HardwarePanelState extends State<HardwarePanel> {
  /// What was last seen on each device, so that coming back shows the controls at once.
  static final _known = Expando<(MpcHardwareModel?, bool)>();

  MpcHardwareModel? _model;
  HardwareControls? _controls;
  var _busy = true;
  var _on = false;
  Object? _error;

  /// The plain button list shown in the picture's place.
  var _list = false;

  /// The phone's layout covers the app's own bars.
  final _overlay = OverlayPortalController()..show();

  @override
  void initState() {
    super.initState();
    final known = _known[widget.device];
    if (known != null) {
      _model = known.$1;
      _on = known.$2;
      _busy = false;
    }
    unawaited(_load(quietly: known != null));
  }

  @override
  void dispose() {
    _controls?.releaseAll();
    super.dispose();
  }

  Future<void> _load({required bool quietly}) async {
    await _guard(() async {
      final name = widget.device.detectedModel ?? await widget.device.modelName();
      _model = mpcHardwareModel(name);
      if (_model != null) _on = await widget.device.hardwareControlsOn();
      _known[widget.device] = (_model, _on);
    }, quietly: quietly);
    if (mounted) widget.onActive(_error == null && _model != null && _on);
  }

  Future<void> _guard(Future<void> Function() work, {bool quietly = false}) async {
    if (mounted && !quietly) setState(() => _busy = true);
    Object? failed;
    try {
      await work();
    } catch (error) {
      failed = error;
    }
    if (mounted) {
      setState(() {
        _busy = false;
        _error = failed;
      });
    }
  }

  Future<void> _switch(bool on) async {
    final agreed = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text(on ? 'Turn hardware controls on?' : 'Turn hardware controls off?'),
        content: Text(
          'The MPC app restarts and an unsaved project is lost. Save your project on the MPC '
          'first.${on ? ' The controls stay on until the MPC is switched off.' : ''}',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Restart')),
        ],
      ),
    );
    if (agreed != true || !mounted) return;
    await _guard(() async {
      if (!on) {
        await widget.device.disableHardwareControls();
        _on = false;
        _known[widget.device] = (_model, false);
        return;
      }
      final arch = await widget.device.architecture();
      final asset = switch (arch) {
        'armv7l' => 'armv7',
        'aarch64' => 'aarch64',
        _ => throw CoreError('This MPC’s processor ($arch) is not supported.'),
      };
      final data = await rootBundle.load('assets/hardware/hwshim-$asset.so');
      await widget.device.enableHardwareControls(
        data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes),
      );
      for (var i = 0; i < 30 && !_on; i++) {
        await Future<void>.delayed(const Duration(seconds: 1));
        _on = await widget.device.hardwareControlsOn();
      }
      if (!_on) throw const CoreError('The MPC app did not come back with the controls.');
      _known[widget.device] = (_model, true);
    });
    if (mounted) widget.onActive(_on);
  }

  HardwareControls _controlsFor(MpcHardwareModel model) =>
      _controls ??= HardwareControls(model: model, send: widget.device.sendHardware);

  /// Everything, for what the layout on show has no button for.
  Future<void> _more(HardwareControls controls) => showModalBottomSheet<void>(
    context: context,
    useRootNavigator: true,
    isScrollControlled: true,
    builder: (sheet) => SafeArea(
      child: SingleChildScrollView(
        padding: EdgeInsets.all(sheet.studio.spaceMd),
        child: _everything(
          sheet,
          controls,
          onOff: () {
            Navigator.pop(sheet);
            unawaited(_switch(false));
          },
        ),
      ),
    ),
  );

  /// Every button, the data wheel and the sliding controls as a plain list, for a model whose
  /// picture does not match what the MPC answers to.
  Widget _everything(
    BuildContext context,
    HardwareControls controls, {
    required VoidCallback onOff,
  }) {
    final tokens = context.studio;
    final model = controls.model;
    Widget key(String label, int note, [IconData? icon]) => SizedBox(
      width: 104,
      child: DeckKey(
        label: label,
        icon: icon,
        onDown: () => controls.down(note),
        onUp: () => controls.up(note),
      ),
    );
    final cursor = mpcCursor(model);
    var strip = 0.0;
    var fader = .5;
    return Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        if (!mpcHardwareTried(model)) ...[
          Text(
            'Not yet tried on this model. If a control does nothing, use the screen itself.',
            textAlign: TextAlign.center,
            style: tokens.caption,
          ),
          SizedBox(height: tokens.spaceSm),
        ],
        Wrap(
          spacing: tokens.spaceXs,
          runSpacing: tokens.spaceXs,
          alignment: WrapAlignment.center,
          children: [
            for (final (label, note) in mpcButtons(model)) key(label, note),
            for (final (label, note) in mpcTransport(model)) key(label, note),
            key('−', dataMinus),
            key('+', dataPlus),
            key('Enter', dataWheelPress),
            if (cursor != null) ...[
              key('Left', cursor.left, Icons.arrow_back),
              key('Up', cursor.up, Icons.arrow_upward),
              key('Down', cursor.down, Icons.arrow_downward),
              key('Right', cursor.right, Icons.arrow_forward),
            ],
          ],
        ),
        if (mpcStripNote(model) != null) ...[
          SizedBox(height: tokens.spaceMd),
          Text('Touch strip', style: tokens.caption),
          StatefulBuilder(
            builder: (context, setStrip) => Slider(
              value: strip,
              onChangeStart: (_) => controls.stripStart(),
              onChanged: (value) {
                setStrip(() => strip = value);
                controls.stripMove(value);
              },
              onChangeEnd: (_) => controls.stripEnd(),
            ),
          ),
        ],
        if (model == MpcHardwareModel.force) ...[
          SizedBox(height: tokens.spaceMd),
          Text('Crossfader', style: tokens.caption),
          StatefulBuilder(
            builder: (context, setFader) => Slider(
              value: fader,
              onChanged: (value) {
                setFader(() => fader = value);
                controls.crossfade(value);
              },
            ),
          ),
        ],
        TextButton(onPressed: onOff, child: const Text('Turn hardware controls off')),
      ],
    );
  }

  /// The screen, with why there are no controls beside or below it.
  Widget _without(Widget message) => LayoutBuilder(
    builder: (context, bounds) => bounds.maxWidth < 700
        ? Column(
            children: [
              Expanded(flex: 2, child: widget.screen),
              Expanded(child: message),
            ],
          )
        : Row(
            children: [
              Expanded(child: widget.screen),
              SizedBox(width: 260, child: message),
            ],
          ),
  );

  Widget _failed(ValueNotifier<Object?> failure) => ValueListenableBuilder(
    valueListenable: failure,
    builder: (context, error, _) => error == null
        ? const SizedBox.shrink()
        : Align(
            alignment: Alignment.bottomCenter,
            child: Padding(
              padding: const EdgeInsets.all(8),
              child: Text(
                '$error',
                maxLines: 2,
                overflow: TextOverflow.ellipsis,
                style: context.studio.caption.copyWith(color: context.studio.danger),
              ),
            ),
          ),
  );

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final model = _model;
    final error = _error == null
        ? null
        : Text('$_error', style: tokens.caption.copyWith(color: tokens.danger));
    if (_busy) return _without(const Center(child: CircularProgressIndicator()));
    if (model == null || !_on) {
      return _without(
        Center(
          child: SingleChildScrollView(
            padding: EdgeInsets.all(tokens.spaceLg),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Text(
                  model == null
                      ? 'There are no hardware controls for this model.'
                      : 'Hardware controls are off on this MPC.',
                  textAlign: TextAlign.center,
                ),
                if (model != null) ...[
                  SizedBox(height: tokens.spaceMd),
                  FilledButton(onPressed: () => _switch(true), child: const Text('Turn on')),
                ],
                if (error != null) ...[SizedBox(height: tokens.spaceSm), error],
              ],
            ),
          ),
        ),
      );
    }
    final controls = _controlsFor(model);
    if (!isDesktop && MediaQuery.sizeOf(context).shortestSide < 600) {
      return OverlayPortal(
        controller: _overlay,
        overlayLocation: OverlayChildLocation.rootOverlay,
        overlayChildBuilder: (context) => Material(
          color: context.studio.surface0,
          child: SafeArea(
            child: Stack(
              fit: StackFit.expand,
              children: [
                Positioned.fill(
                  child: PhoneDeck(
                    controls: controls,
                    screen: widget.screen,
                    deviceName: widget.deviceName,
                    onClose: widget.onClose,
                    onFullScreen: widget.onFullScreen,
                    onMore: () => unawaited(_more(controls)),
                  ),
                ),
                _failed(controls.error),
              ],
            ),
          ),
        ),
        child: const SizedBox.expand(),
      );
    }
    final listButton = OutlinedButton.icon(
      onPressed: () => setState(() => _list = !_list),
      icon: Icon(_list ? Icons.photo_outlined : Icons.grid_view, size: 16),
      label: Text(_list ? 'Picture' : 'Button list'),
    );
    return Stack(
      fit: StackFit.expand,
      children: [
        Positioned.fill(
          child: _list
              ? _without(
                  SingleChildScrollView(
                    padding: EdgeInsets.all(tokens.spaceSm),
                    child: Column(
                      children: [
                        listButton,
                        SizedBox(height: tokens.spaceSm),
                        _everything(context, controls, onOff: () => unawaited(_switch(false))),
                      ],
                    ),
                  ),
                )
              : PhotoDeck(
                  controls: controls,
                  screen: widget.screen,
                  onFullScreen: widget.onFullScreen,
                  menu: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      listButton,
                      SizedBox(width: tokens.spaceXs),
                      OutlinedButton.icon(
                        onPressed: () => unawaited(_more(controls)),
                        icon: const Icon(Icons.more_horiz, size: 16),
                        label: const Text('More'),
                      ),
                    ],
                  ),
                ),
        ),
        _failed(controls.error),
      ],
    );
  }
}
