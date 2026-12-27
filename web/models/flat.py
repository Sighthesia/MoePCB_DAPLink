from gerbonara import GerberFile
from PIL import Image, ImageDraw
import cairosvg, glob, io

for n in ["Reimu", "Cirno"]:
    f = GerberFile.open(glob.glob(n + "/*GKO")[0])
    bounds = ((-55, -55), (55, 55)) if n == "Reimu" else ((-27, -5), (83, 105))
    svg = str(f.to_svg(force_bounds=bounds, fg="white", bg="black"))
    mask = (
        Image.open(
            io.BytesIO(
                cairosvg.svg2png(
                    bytestring=svg.encode(), output_width=2048, output_height=2048
                )
            )
        )
        .convert("L")
        .point(lambda x: 255 if x > 0 else 0)
    )
    ImageDraw.floodfill(mask, (0, 0), 128)
    mask = mask.point(lambda x: 0 if x == 128 else 255)
    a = Image.open(n + "T.png")
    a.putalpha(mask)
    a.resize((1024, 1024)).save(n + ".webp", lossless=True)
