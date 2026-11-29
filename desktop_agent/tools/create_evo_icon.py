"""Generate the deterministic EVO Desktop application icon."""

from __future__ import annotations

import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


def build_icon() -> Image.Image:
    size = 256
    image = Image.new("RGBA", (size, size), (5, 7, 10, 255))
    draw = ImageDraw.Draw(image)
    draw.rounded_rectangle((32, 32, 224, 224), radius=64, fill=(11, 20, 28, 255),
                           outline=(61, 225, 211, 255), width=8)
    try:
        font = ImageFont.truetype("segoeuib.ttf", 64)
    except OSError:
        font = ImageFont.load_default()
    bounds = draw.textbbox((0, 0), "EVO", font=font)
    width, height = bounds[2] - bounds[0], bounds[3] - bounds[1]
    draw.text(((size - width) / 2, (size - height) / 2 - 8), "EVO",
              fill=(244, 247, 251, 255), font=font)
    draw.ellipse((112, 187, 144, 219), fill=(61, 225, 211, 255))
    return image


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: create_evo_icon.py OUTPUT.ico")
    output = Path(sys.argv[1])
    output.parent.mkdir(parents=True, exist_ok=True)
    build_icon().save(output, format="ICO", sizes=[(16, 16), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
