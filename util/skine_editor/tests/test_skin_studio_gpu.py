# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native GPU scene preview: real C++ producers, CPU reference raster."""
import base64
from io import BytesIO
import os
from pathlib import Path
import sys
import unittest

from PIL import Image

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'util/skine_editor'))
import skin_bridge as bridge
import skin_gpu_preview as preview


class GpuPreviewTests(unittest.TestCase):
    def test_native_render(self):
        try:
            preview.renderer()
        except ValueError as exc:
            if os.environ.get('SYNTHYBOY_GPU_PREVIEW'):
                raise
            self.skipTest(str(exc))
        for kind in preview.KINDS:
            with self.subTest(kind=kind):
                args = {'kind': kind, 'width': 400, 'height': 200, 'value': 0.25}
                first = bridge.dispatch('renderGpuPreview', args)
                self.assertEqual(first['fidelity'], 'production-scene-cpu-fixture')
                pixels = Image.open(BytesIO(base64.b64decode(first['pngBase64'])))
                self.assertEqual(pixels.size, (400, 200))
                self.assertGreater(len(pixels.getcolors(400*200)), 20)
                self.assertEqual(first['pngBase64'], bridge.dispatch('renderGpuPreview', args)['pngBase64'])
                args['value'] = 0.75
                self.assertNotEqual(first['pngBase64'], bridge.dispatch('renderGpuPreview', args)['pngBase64'])

    def test_document_theme(self):
        try:
            preview.renderer()
        except ValueError as exc:
            if os.environ.get('SYNTHYBOY_GPU_PREVIEW'):
                raise
            self.skipTest(str(exc))
        source = ROOT / 'skin'
        from skin_document import revision
        args = {'kind':'env', 'source':str(source), 'revision':revision(source), 'look':1}
        first = bridge.dispatch('renderGpuPreview', args)
        self.assertEqual(first['revision'], args['revision'])
        args['look'] = 2
        self.assertNotEqual(first['pngBase64'], bridge.dispatch('renderGpuPreview', args)['pngBase64'])

    def test_invalid_inputs_and_page_mapping(self):
        self.assertEqual(bridge.dispatch('gpuPreviewOptions', {'tab':'Osc A'})['preferred'], 'osc')
        with self.assertRaises(ValueError):
            bridge.dispatch('renderGpuPreview', {'kind':'osc', 'width':10000})
        with self.assertRaisesRegex(ValueError, 'Stale'):
            bridge.dispatch('renderGpuPreview', {'kind':'osc', 'source': str(ROOT / 'skin'), 'revision':'old'})


if __name__ == '__main__':
    unittest.main()
