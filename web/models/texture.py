from gerbonara import GerberFile
import glob, cairosvg, io
from PIL import Image

for name in ["Cirno", "Reimu"]:
    for side in ["T", "B"]:

        def layer(id):
            f = GerberFile.open(glob.glob(name + "/*.G" + side + id)[0])
            svg = str(
                f.to_svg(
                    force_bounds=((-55, -55), (55, 55))
                    if name == "Reimu"
                    else ((-27, -5), (83, 105)),
                    fg="white",
                    bg="black",
                )
            )
            return Image.open(
                io.BytesIO(
                    cairosvg.svg2png(
                        bytestring=svg.encode(), output_width=2048, output_height=2048
                    )
                )
            ).convert("L")

        mask = layer("S")
        copper = layer("L")
        silk = layer("O")
        a = Image.new("RGB", mask.size, "#1254a6" if name == "Cirno" else "#b52239")
        a.paste("#b3a36a", mask=mask)
        a.paste(
            "#f2c66b", mask=Image.composite(copper, Image.new("L", mask.size), mask)
        )
        a.paste("#fffdfa", mask=silk)
        a.save(name + side + ".png")
