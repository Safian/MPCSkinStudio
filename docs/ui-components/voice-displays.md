# Master displays and native readouts

The glide slope is a skin element: the film strip `Image` `Master Glide Curve` (component `components/native/glide_curve`, 33 frames of 228 x 244 px, one strip of 228 x 8052 px) bound to the engine parameter `master.portamento.slope`; frame `i` shows the slope `-8 + 0.5 i` (the host shows the nearest frame). The plugin draws nothing on the Master page.

The output peaks, the voice count and the clip state are plain state in `MasterUi`, shown by host-native widgets. Peaks keep independent L/R hold levels; `updateHold` falls by 0.5 per second. The clip state comes from `IInstanceView::pollMasterClip`; its `ClipHold` latch lives in `ui/clip_hold.h` and clears through the native host callback.

`MasterUi` publishes those values with `setNativeMasterOutput`.

The current screen image is [master](../screens/master.jpg).
