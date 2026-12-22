# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared MPC Meter artwork and data model component.

Also carries the integrated metering block built on the native Meter:
- Independent native L/R peak meters (segmented SDK images); no RMS alias
- Floating Peak Hold indicator (peakHoldSize and peakHoldColour)
- Calibrated audio dBFS scale markings (-60, -24, -12, -6, 0 dBFS)
- Honest CLIP state: only if an actual engine clip readout is available and calibrated;
  never invents clip latch or red flags from fader gain position.
"""
import struct
import zlib

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = ImageDraw = None

from components.style import (
    argb as _style_argb,
    rgb as _style_rgb,
    size as _style_size,
)

METER_ASSETS = ("mixer_meter_idle.png", "mixer_meter_peak.png")


def meter_data(direction="Up", hold=True, assets=METER_ASSETS):
    return {
        "version": 3,
        "direction": direction,
        "invert": False,
        "inactiveImage": assets[0],
        "peakImage": assets[1],
        "rmsImage": "",
        "peakHandle": "Peak",
        "rmsHandle": "",
        "peakHoldHandle": "Hold" if hold else "",
        "peakHoldSize": _style_size('meter.peak_hold.height'),
        "peakHoldColour": _style_argb("text.icon"),
    }


def write_meter_assets(directory):
    from pathlib import Path
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    for filename, colour in zip(METER_ASSETS, (_style_rgb("meter.idle"), _style_rgb("meter.peak"))):
        width, height = _style_size('meter.width'), _style_size('meter.height')
        rows = (b"\0" + bytes(colour) * width) * height
        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
        (directory / filename).write_bytes(png + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def stereo_meter_images(height, clip=False):
    """SDK Meter full-size images. Peak reveals these pixels; this is not a filmstrip.

    -60..0 dBFS, green below -6, amber -6..-1, red only -1..0. No RMS is supplied.
    """
    from PIL import Image, ImageDraw
    width = _style_size('meter.stereo.channel_width')
    if clip:
        return (Image.new('RGBA', (width, height), _style_rgb('meter.idle')),
                Image.new('RGBA', (width, height), _style_rgb('accent.red')))
    idle = Image.new('RGBA', (width, height), _style_rgb('surface.control'))
    peak = idle.copy()
    off, on = ImageDraw.Draw(idle), ImageDraw.Draw(peak)
    segment = _style_size('meter.stereo.segment_height')
    gap = _style_size('meter.stereo.segment_gap')
    for bottom in range(height - 1, -1, -(segment + gap)):
        top = bottom - segment + 1
        if top < 0:
            break
        db = -60.0 + 60.0 * (height - 1 - (top + bottom) / 2) / max(1, height - 1)
        colour = 'accent.red' if db >= -1.0 else 'meter.warning' if db >= -6.0 else 'meter.peak'
        off.rectangle((0, top, width - 1, bottom), fill=_style_rgb('meter.idle'))
        on.rectangle((0, top, width - 1, bottom), fill=_style_rgb(colour))
    return idle, peak


def stereo_meter_assets(height):
    return (f'mixer_meter_{height}_idle.png', f'mixer_meter_{height}_peak.png')


def write_stereo_meter_assets(directory, height):
    from pathlib import Path
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    cap = _style_size('meter.stereo.clip_height')
    signal_height = height - cap - _style_size('meter.stereo.clip_gap')
    for filename, image in zip(stereo_meter_assets(signal_height), stereo_meter_images(signal_height)):
        image.save(directory / filename)
    for filename, image in zip(('mixer_meter_clip_idle.png', 'mixer_meter_clip_peak.png'), stereo_meter_images(cap, clip=True)):
        image.save(directory / filename)


def render_stereo_meter(height, values):
    """Offline composition of the same full-size SDK Meter images and read-only fields."""
    if Image is None:
        raise RuntimeError("Pillow is required for Meter")
    width = _style_size('mixer_strip.meter.width')
    channel_w = _style_size('meter.stereo.channel_width')
    gap = _style_size('meter.stereo.channel_gap')
    clip_h = _style_size('meter.stereo.clip_height')
    offset_y = clip_h + _style_size('meter.stereo.clip_gap')
    signal_h = height - offset_y
    out = Image.new('RGBA', (width, height), _style_rgb('surface.control'))
    for channel, x in (('L', 0), ('R', channel_w + gap)):
        off, on = stereo_meter_images(signal_h)
        peak = max(0.0, min(1.0, float(values.get('Peak' + channel, 0))))
        hold = max(0.0, min(1.0, float(values.get('Hold' + channel, 0))))
        visible = round(peak * signal_h)
        if visible: off.paste(on.crop((0, signal_h - visible, channel_w, signal_h)), (0, signal_h - visible))
        d = ImageDraw.Draw(off)
        if hold > 0:
            line_y = max(0, min(signal_h - 1, round((1.0 - hold) * signal_h)))
            d.rectangle((0, line_y, channel_w - 1, min(signal_h - 1, line_y + _style_size('meter.peak_hold.height') - 1)), fill=_style_rgb('text.icon'))
        out.alpha_composite(off, (x, offset_y))
        clip = float(values.get('Clip' + channel, 0)) > 0
        out.alpha_composite(stereo_meter_images(clip_h, clip=True)[int(clip)], (x, 0))
    return out


def render_catalog(output_dir=None):
    """Write meter assets, stereo strips, and catalog-active.png into meter/img/."""
    if Image is None:
        raise RuntimeError("Pillow is required for Meter")
    from pathlib import Path
    out = Path(output_dir) if output_dir is not None else Path(__file__).resolve().parent / "img"
    out.mkdir(parents=True, exist_ok=True)
    write_meter_assets(out)
    for height in (_style_size("mixer_strip.fader.height_source"), _style_size("mixer_strip.fader.height_bus")):
        write_stereo_meter_assets(out, height)
    with Image.open(out / "mixer_meter_idle.png") as idle, Image.open(out / "mixer_meter_peak.png") as peak:
        card = idle.convert("RGBA")
        start = card.height // 2
        card.paste(peak.crop((0, start, card.width, card.height)), (0, start))
    card.save(out / "catalog-active.png")
    return out / "catalog-active.png"


__all__ = [
    "METER_ASSETS",
    "render_stereo_meter",
    "meter_data",
    "write_meter_assets",
    "stereo_meter_images",
    "stereo_meter_assets",
    "write_stereo_meter_assets",
    "render_catalog",
]


if __name__ == "__main__":
    render_catalog()
