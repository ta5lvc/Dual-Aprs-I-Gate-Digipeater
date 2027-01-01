#!/usr/bin/env python3
# APRS ikon sprite sheet olusturucu - web panelindeki "Pusula" kartinin kullandigi
# data/icons/sprite.png (birincil tablo, '/') ve data/icons/sprite_alt.png (alternatif
# tablo, '\') dosyalarini kaynak PNG'lerden (icons_transparent/, icons1_transparent/)
# yeniden uretir.
#
# Her kaynak ikon (icon_r{satir}_c{sutun}.png, 500x500) kendi icerigine gore kirpilip
# (seffaf kenar bosluklari atilir) oranini koruyarak 28x28'e sigdirilir ve 32x32'lik
# hucrenin TAM ORTASINA yapistirilir - boylece kaynak PNG'lerin kenar bosluklari ne kadar
# tutarsiz olursa olsun, web panelindeki 33x33'luk cerceve icinde TUM ikonlar ayni sekilde
# ortalanmis gorunur (bkz. Afsk_web_dashboard.cpp / Lora_web_dashboard.cpp #cpicon).
#
# Kullanim: python3 build_sprites.py
# Gereksinim: pip install pillow

from PIL import Image

CELL = 32
PAD = 2  # hucre kenarindan toplam bosluk (icerik CELL-PAD*2 = 28x28'e sigdirilir)
TARGET = CELL - PAD * 2
COLS = 16
ROWS = 6


def build_sprite(src_dir, out_path):
    sheet = Image.new('RGBA', (CELL * COLS, CELL * ROWS), (0, 0, 0, 0))
    for r in range(ROWS):
        for c in range(COLS):
            path = f'{src_dir}/icon_r{r}_c{c}.png'
            im = Image.open(path).convert('RGBA')
            bbox = im.getbbox()  # seffaf olmayan icerigin sinirlayici kutusu
            if bbox:
                im = im.crop(bbox)
            w, h = im.size
            scale = TARGET / max(w, h)
            new_w, new_h = max(1, round(w * scale)), max(1, round(h * scale))
            im = im.resize((new_w, new_h), Image.LANCZOS)
            cell = Image.new('RGBA', (CELL, CELL), (0, 0, 0, 0))
            ox = (CELL - new_w) // 2
            oy = (CELL - new_h) // 2
            cell.paste(im, (ox, oy), im)
            sheet.paste(cell, (c * CELL, r * CELL), cell)

    # LittleFS'in 128KB'lik bolumune (data/icons altinda iki sprite paylasiyor) uygun
    # kalmasi icin RGBA yerine indexed/palette PNG'ye cevrilir (beyaz zemin uzerine
    # duzlestirilir - #cpicon zaten CSS'te background-color:#fff kullaniyor).
    flat = Image.new('RGB', sheet.size, (255, 255, 255))
    flat.paste(sheet, mask=sheet.split()[3])
    indexed = flat.convert('P', palette=Image.ADAPTIVE, colors=256)
    indexed.save(out_path, optimize=True)
    print(f'saved {out_path} {indexed.size}')


if __name__ == '__main__':
    build_sprite('icons_transparent', 'data/icons/sprite.png')
    build_sprite('icons1_transparent', 'data/icons/sprite_alt.png')
