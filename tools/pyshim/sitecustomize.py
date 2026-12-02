# without libraqm: Pillow refuses direction/language/features; drop them (the fonts are plain Latin text).
# Pillow 13's ImageDraw passes them positionally, so they are cleared by name through the signature.
try:
    import inspect
    from PIL import ImageFont, features
    if not features.check("raqm"):
        F = ImageFont.FreeTypeFont
        DROP = ("direction", "language", "features")
        for name in ("getmask2", "getbbox", "getlength", "getmask"):
            orig = getattr(F, name, None)
            if orig is None:
                continue
            def wrap(orig):
                sig = inspect.signature(orig)
                def f(self, *a, **k):
                    b = sig.bind(self, *a, **k)
                    for x in DROP:
                        if x in b.arguments:
                            b.arguments[x] = None
                    return orig(*b.args, **b.kwargs)
                return f
            setattr(F, name, wrap(orig))
except Exception:
    pass
