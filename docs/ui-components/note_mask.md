# NoteMask

The Transpose Snap card in Wavetable Setup shows one octave of native toggle buttons. The full-height white keys run from C to B. The shorter black keys sit over their boundaries in groups of two and three. Cyan marks the notes in the scale.

The `note_mask` size tokens set the dimensions. `components/native/note_mask/note_mask.py` draws the key artwork with the shared Button gradient recipe and generates `oscNoteMask`. Black keys are placed above white keys in the paint and touch order.

The piano binds `Note0` through `Note11` to the note-mask bank. A tap changes one bit of `transpose_snap` and preserves the Snap Note bit. Editing the set selects Custom. An empty set turns snapping off.

See the [component catalogue entry](../../components/native/note_mask/catalog.json) and the [component test](https://github.com/Safian/SynthyBoy/blob/main/scripts/tests/test_native_note_mask.py).
