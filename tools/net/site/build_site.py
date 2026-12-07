"""(2026-12-07, owner: "sube la guia de instalacion ahi y hazle seo a la pagina ... haz una landing page") sotosmashclub.com:
builds the site's static files into an output folder, which deploy_site.sh copies to /var/www/sotosmashclub on the server.

    py -3 tools/net/site/build_site.py <guides folder (dist/fuentes/guia_en_linea)> <pdf folder (dist)> <out folder>

The landing pages (index.html, en/index.html), site.css and favicon.svg are copied as they are; each guide becomes a page
of its own with the site's bar above it, its own title, description, canonical and language links (guia/, guia/torneos/,
en/guide/, en/guide/tournaments/); the guide PDFs go to descargas/; robots.txt and sitemap.xml are written. Caddy serves
the folder for these paths only; everything else stays the lobby's (ladder, live, tournaments, api).
No game content in this file. SPDX-License-Identifier: GPL-3.0-or-later"""
import datetime
import os
import re
import shutil
import sys

SITE = "https://sotosmashclub.com"
HERE = os.path.dirname(os.path.abspath(__file__))
# (source, page path, language, title, description, its other-language page)
GUIDES = [
    ("guia_es_web.html", "guia/", "es", "Guía de instalación: Smash Ultimate en PC con rollback | Soto Smash Club",
     "Paso a paso para instalar Super Smash Bros. Ultimate en PC desde tu propia copia, actualizarlo y jugar en línea con rollback, ranking y replays.",
     "en/guide/"),
    ("guia_torneos_es.html", "guia/torneos/", "es", "Torneos de Smash Ultimate en PC: guía | Soto Smash Club",
     "Cómo inscribirte y jugar torneos de Smash Ultimate en PC dentro del juego: brackets, bans de escenarios, espectadores y disputas.",
     "en/guide/tournaments/"),
    ("guide_en.html", "en/guide/", "en", "Install Guide: Smash Ultimate on PC with Rollback | Soto Smash Club",
     "Step by step: install Super Smash Bros. Ultimate on PC from your own copy, keep it updated and play online with rollback, rankings and replays.",
     "guia/"),
    ("tournament_guide_en.html", "en/guide/tournaments/", "en", "Smash Ultimate PC Tournaments: Guide | Soto Smash Club",
     "How to sign up for and play Smash Ultimate tournaments on PC inside the game: brackets, stage bans, spectators and disputes.",
     "guia/torneos/"),
]
PDFS = ["Guia_SSBU_en_linea.pdf", "SSBU_Online_Guide_English.pdf"]
TORNEO_PDFS = [("Guia_Torneos_SSBU_*.pdf", "Guia_Torneos_SSBU.pdf"), ("SSBU_Tournament_Guide_English_*.pdf", "SSBU_Tournament_Guide_English.pdf")]
BAR = {"es": ('<a href="/"><b>Soto Smash Club</b></a><span class="sp"><a href="/guia/">Instalar</a><a href="/guia/torneos/">Torneos</a>'
              '<a href="/ladder">Ranking</a><a href="/descargas/Guia_SSBU_en_linea.pdf">PDF</a><a href="/{alt}" hreflang="en">English</a></span>'),
       "en": ('<a href="/en/"><b>Soto Smash Club</b></a><span class="sp"><a href="/en/guide/">Install</a><a href="/en/guide/tournaments/">Tournaments</a>'
              '<a href="/ladder">Rankings</a><a href="/descargas/SSBU_Online_Guide_English.pdf">PDF</a><a href="/{alt}" hreflang="es">Español</a></span>')}


def head(lang, path, title, desc, alt):
    es, en = (path, alt) if lang == "es" else (alt, path)
    return ('<meta name="viewport" content="width=device-width, initial-scale=1">\n'
            '<title>%s</title>\n<meta name="description" content="%s">\n<link rel="canonical" href="%s/%s">\n'
            '<link rel="alternate" hreflang="es" href="%s/%s">\n<link rel="alternate" hreflang="en" href="%s/%s">\n'
            '<link rel="alternate" hreflang="x-default" href="%s/%s">\n'
            '<meta property="og:type" content="article">\n<meta property="og:site_name" content="Soto Smash Club">\n'
            '<meta property="og:title" content="%s">\n<meta property="og:description" content="%s">\n<meta property="og:url" content="%s/%s">\n'
            '<meta property="og:image" content="%s/og.png">\n<meta name="twitter:card" content="summary_large_image">\n'
            '<link rel="icon" href="/favicon.svg" type="image/svg+xml">\n'
            '<style>.guide-bar{background:#0e0f13;border-bottom:1px solid #2a2e39;font:15px "Segoe UI",system-ui,sans-serif}'
            '.guide-bar .wrap{max-width:1080px;margin:0 auto;padding:0 20px;display:flex;gap:16px;align-items:center;min-height:54px;flex-wrap:wrap}'
            '.guide-bar a{color:#eef0f4;text-decoration:none}.guide-bar .sp{margin-left:auto;display:flex;gap:14px;flex-wrap:wrap}'
            '.guide-bar .sp a{color:#ffb547}@media print{.guide-bar{display:none}}</style>\n'
            % (title, desc, SITE, path, SITE, es, SITE, en, SITE, es, title, desc, SITE, path, SITE))


def guide_page(src, lang, path, title, desc, alt):
    t = open(src, encoding="utf-8").read()
    t = re.sub(r"<title>.*?</title>\s*", "", t, count=1, flags=re.S)
    t = re.sub(r'<meta name="claude:[^>]*>\s*', "", t)
    bar = '<nav class="guide-bar"><div class="wrap">%s</div></nav>\n' % BAR[lang].format(alt=alt)
    h = head(lang, path, title, desc, alt)
    if "<body" in t:                                    # a whole document (the print guides): our head in, the bar after <body>
        t = re.sub(r"(<head[^>]*>(?:\s*<meta charset=[^>]*>)?)", lambda m: m.group(1) + "\n" + h, t, count=1)
        t = re.sub(r"(<body[^>]*>)", lambda m: m.group(1) + "\n" + bar, t, count=1)
        return t
    return ('<!DOCTYPE html>\n<html lang="%s">\n<head>\n<meta charset="utf-8">\n%s%s</head>\n<body>\n%s%s\n</body>\n</html>\n'
            % (lang, h, _head_part(t), bar, _body_part(t)))


def _head_part(t):                                      # a fragment (the web guide): its <style> blocks go in the head
    return "".join(re.findall(r"<style>.*?</style>\s*", t, flags=re.S))


def _body_part(t):
    return re.sub(r"<style>.*?</style>\s*", "", t, flags=re.S)


def newest(folder, pattern):
    import glob
    c = sorted(glob.glob(os.path.join(folder, pattern)))
    return c[-1] if c else None


def main(guides, pdfs, out):
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out)
    for f in ("index.html", "en/index.html", "site.css", "favicon.svg"):
        os.makedirs(os.path.dirname(os.path.join(out, f)) or out, exist_ok=True)
        shutil.copy2(os.path.join(HERE, f), os.path.join(out, f))
    if os.path.exists(os.path.join(HERE, "og.png")):
        shutil.copy2(os.path.join(HERE, "og.png"), os.path.join(out, "og.png"))
    for src, path, lang, title, desc, alt in GUIDES:
        d = os.path.join(out, path)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "index.html"), "w", encoding="utf-8", newline="\n") as f:
            f.write(guide_page(os.path.join(guides, src), lang, path, title, desc, alt))
    os.makedirs(os.path.join(out, "descargas"), exist_ok=True)
    for p in PDFS:
        shutil.copy2(os.path.join(pdfs, p), os.path.join(out, "descargas", p))
    for pat, name in TORNEO_PDFS:
        p = newest(pdfs, pat)
        if p:
            shutil.copy2(p, os.path.join(out, "descargas", name))
    today = datetime.date.today().isoformat()
    pages = [("", "1.0"), ("en/", "0.9")] + [(g[1], "0.8") for g in GUIDES] + [("ladder", "0.6"), ("tournaments", "0.5"), ("live", "0.5")]
    with open(os.path.join(out, "sitemap.xml"), "w", encoding="utf-8", newline="\n") as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n')
        for p, pr in pages:
            f.write("  <url><loc>%s/%s</loc><lastmod>%s</lastmod><priority>%s</priority></url>\n" % (SITE, p, today, pr))
        f.write("</urlset>\n")
    with open(os.path.join(out, "robots.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("User-agent: *\nAllow: /\nDisallow: /api/\nDisallow: /hls/\nDisallow: /webrtc/\nDisallow: /ssbu-logs\n\nSitemap: %s/sitemap.xml\n" % SITE)
    n = sum(len(fs) for _, _, fs in os.walk(out))
    print("site: %d files in %s" % (n, out))


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
