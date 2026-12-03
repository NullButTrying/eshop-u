"""Generate the eShop-U UI icons (SVG with gradient, outline and drop shadow, Wii U style).
Usage: python tools/make_icons.py   (writes to shop/ninja/img/)"""
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shop', 'ninja', 'img')

G = ('#d0d0d0', '#7a7a7a', '#5a5a5a')   # gray: top, bottom, outline
L = ('#f2f2f2', '#a9a9a9', '#6a6a6a')   # light gray (X on the dark Close tile)
O = ('#ffb35c', '#e8620a', '#b9500c')   # orange
SKIN = ('#ffe0c0', '#e9b98a', '#7a5330')


def grad(gid, c):
    # userSpaceOnUse: ONE gradient across the whole 48x48 icon, so separate shapes
    # (e.g. the magnifier's ring and handle) read as a single piece.
    return ("<linearGradient id='%s' gradientUnits='userSpaceOnUse' x1='0' y1='5' x2='0' y2='44'><stop offset='0' stop-color='%s'/>"
            "<stop offset='1' stop-color='%s'/></linearGradient>" % (gid, c[0], c[1]))


def svg(name, c, body, extra=''):
    s = ("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 48 48'><defs>" + grad('g', c) +
         "<linearGradient id='h' x1='0' y1='0' x2='0' y2='1'><stop offset='0' stop-color='#fff' stop-opacity='.75'/>"
         "<stop offset='1' stop-color='#fff' stop-opacity='0'/></linearGradient>"
         "<filter id='s' x='-20%' y='-20%' width='140%' height='150%'><feGaussianBlur in='SourceAlpha' stdDeviation='0.8'/>"
         "<feOffset dy='1.2'/><feComponentTransfer><feFuncA type='linear' slope='.45'/></feComponentTransfer>"
         "<feMerge><feMergeNode/><feMergeNode in='SourceGraphic'/></feMerge></filter></defs>"
         "<g filter='url(#s)'>" + body.replace('{f}', 'url(#g)').replace('{o}', c[2]) + "</g>" + extra + "</svg>")
    with open(os.path.join(OUT, name + '.svg'), 'w', encoding='utf-8') as fh:
        fh.write(s)


# Both outlines first, then both fills: ring and handle join without a seam (one piece).
MAG = ("<circle cx='20' cy='20' r='11' fill='none' stroke='{o}' stroke-width='7.5'/>"
       "<path d='M28 28l11 11' stroke='{o}' stroke-width='9' stroke-linecap='round'/>"
       "<circle cx='20' cy='20' r='11' fill='none' stroke='{f}' stroke-width='5'/>"
       "<path d='M28 28l11 11' stroke='{f}' stroke-width='6' stroke-linecap='round'/>")
HL_MAG = "<path d='M12 14a10 10 0 0 1 9-5' fill='none' stroke='#fff' stroke-opacity='.8' stroke-width='2' stroke-linecap='round'/>"

# side menu (gray)
svg('search', G, MAG, HL_MAG)
svg('wallet', G, "<rect x='5' y='13' width='36' height='26' rx='4' fill='{f}' stroke='{o}' stroke-width='1.5'/>"
                 "<rect x='9' y='8' width='26' height='8' rx='2' fill='#e8e8e8' stroke='{o}' stroke-width='1.2'/>"
                 "<rect x='28' y='21' width='15' height='10' rx='3' fill='#fafafa' stroke='{o}' stroke-width='1.5'/>"
                 "<circle cx='33' cy='26' r='2' fill='{o}'/>",
    "<rect x='7' y='15' width='32' height='7' rx='3' fill='url(#h)'/>")
BACK = ("<path d='M19 9L6 21l13 12' fill='none' stroke='%s' stroke-width='%s' stroke-linecap='round' stroke-linejoin='round'/>"
        "<path d='M8 21h19a11 11 0 0 1 0 22h-7' fill='none' stroke='%s' stroke-width='%s' stroke-linecap='round'/>")
svg('back', G, BACK % ('{o}', 8.5, '{o}', 8.5) + BACK % ('{f}', 5.5, '{f}', 5.5))
svg('close', L, "<path d='M13 13l22 22M35 13L13 35' stroke='{o}' stroke-width='10' stroke-linecap='round'/>"
                "<path d='M13 13l22 22M35 13L13 35' stroke='{f}' stroke-width='6.5' stroke-linecap='round'/>")
svg('home', O, "<path d='M9 18h30l-3.5 23h-23z' fill='{f}' stroke='{o}' stroke-width='1.5' stroke-linejoin='round'/>"
               "<path d='M17 18v-4a7 7 0 0 1 14 0v4' fill='none' stroke='{o}' stroke-width='4'/>",
    "<path d='M11 20h26l-.6 4H11.6z' fill='url(#h)'/>")
svg('mii', SKIN, "<path d='M7 45q2-15 17-15t17 15z' fill='#d83a3a' stroke='#8e2020' stroke-width='1.2'/>"
                 "<circle cx='24' cy='17' r='10' fill='{f}' stroke='{o}' stroke-width='1.5'/>"
                 "<path d='M14 15q10-12 20 0q-2-9-10-9t-10 9z' fill='#5b3b1e'/>"
                 "<circle cx='20' cy='18' r='1.4' fill='#333'/><circle cx='28' cy='18' r='1.4' fill='#333'/>"
                 "<path d='M21 23q3 2 6 0' fill='none' stroke='#a0522d' stroke-width='1.2' stroke-linecap='round'/>")

# orange (top bar / My Menu)
svg('search-o', O, MAG, HL_MAG)
svg('pencil', O, "<path d='M9 39l3-11 21-21 8 8-21 21z' fill='{f}' stroke='{o}' stroke-width='1.5' stroke-linejoin='round'/>"
                 "<path d='M9 39l3-11 8 8z' fill='#ffe2c4' stroke='{o}' stroke-width='1.2' stroke-linejoin='round'/>",
    "<path d='M14 28l19-19 2 2-19 19z' fill='url(#h)'/>")
svg('charts', O, "<rect x='6' y='25' width='10' height='16' rx='2' fill='{f}' stroke='{o}' stroke-width='1.3'/>"
                 "<rect x='19' y='12' width='10' height='29' rx='2' fill='{f}' stroke='{o}' stroke-width='1.3'/>"
                 "<rect x='32' y='19' width='10' height='22' rx='2' fill='{f}' stroke='{o}' stroke-width='1.3'/>",
    "<rect x='20' y='13' width='8' height='6' rx='2' fill='url(#h)'/><rect x='7' y='26' width='8' height='5' rx='2' fill='url(#h)'/>"
    "<rect x='33' y='20' width='8' height='5' rx='2' fill='url(#h)'/>")
svg('news', O, "<path d='M38 17h3a3 3 0 0 1 3 3v12a3 3 0 0 1-3 3h-2v6l-7-6H22a3 3 0 0 1-3-3v-1h13a6 6 0 0 0 6-6z' fill='#f7b06e' stroke='{o}' stroke-width='1.2'/>"
               "<path d='M7 8h25a3 3 0 0 1 3 3v14a3 3 0 0 1-3 3H17l-8 7v-7H7a3 3 0 0 1-3-3V11a3 3 0 0 1 3-3z' fill='{f}' stroke='{o}' stroke-width='1.3'/>",
    "<rect x='6' y='10' width='27' height='7' rx='3' fill='url(#h)'/>")
svg('check', O, "<path d='M9 25l10 10 20-22' fill='none' stroke='{o}' stroke-width='9' stroke-linecap='round' stroke-linejoin='round'/>"
                "<path d='M9 25l10 10 20-22' fill='none' stroke='{f}' stroke-width='6' stroke-linecap='round' stroke-linejoin='round'/>")
svg('list', O, "<rect x='6' y='6' width='36' height='37' rx='4' fill='#fff' stroke='{o}' stroke-width='1.5'/>"
               "<path d='M12 16h4M12 25h4M12 34h4' stroke='{f}' stroke-width='4' stroke-linecap='round'/>"
               "<path d='M20 16h16M20 25h16M20 34h16' stroke='#bdbdbd' stroke-width='3.5' stroke-linecap='round'/>")
DL = ("<path d='M24 6v22M13 19l11 11 11-11' fill='none' stroke='%s' stroke-width='%s' stroke-linecap='round' stroke-linejoin='round'/>")
svg('download', O, DL % ('{o}', 8) + DL % ('{f}', 5) +
    "<rect x='7' y='35' width='34' height='7' rx='3' fill='{f}' stroke='{o}' stroke-width='1.3'/>")
svg('gear', O, "<path d='M24 4l4 5 6-2 1 6 6 1-2 6 5 4-5 4 2 6-6 1-1 6-6-2-4 5-4-5-6 2-1-6-6-1 2-6-5-4 5-4-2-6 6-1 1-6 6 2z' fill='{f}' stroke='{o}' stroke-width='1.3' stroke-linejoin='round'/>"
               "<circle cx='24' cy='24' r='7' fill='#fff' stroke='{o}' stroke-width='1.5'/>")
svg('activity', O, "<rect x='7' y='5' width='34' height='38' rx='4' fill='#fff' stroke='{o}' stroke-width='1.5'/>"
                   "<rect x='7' y='5' width='34' height='9' rx='4' fill='{f}'/>"
                   "<path d='M13 22h22M13 29h22M13 36h14' stroke='#bdbdbd' stroke-width='3' stroke-linecap='round'/>")
svg('funds', O, "<circle cx='24' cy='24' r='18' fill='{f}' stroke='{o}' stroke-width='1.5'/>"
                "<path d='M24 14v20M16 24h16' stroke='#fff' stroke-width='5' stroke-linecap='round'/>",
    "<ellipse cx='24' cy='15' rx='12' ry='6' fill='url(#h)'/>")
svg('music', O, "<path d='M18 34V10l20-4v24' fill='none' stroke='{o}' stroke-width='3.5' stroke-linejoin='round'/>"
                "<ellipse cx='13' cy='35' rx='6' ry='5' fill='{f}' stroke='{o}' stroke-width='1.3'/>"
                "<ellipse cx='33' cy='31' rx='6' ry='5' fill='{f}' stroke='{o}' stroke-width='1.3'/>")
svg('dpad', O, "<path d='M18 6h12v12h12v12H30v12H18V30H6V18h12z' fill='{f}' stroke='{o}' stroke-width='1.5' stroke-linejoin='round'/>"
               "<circle cx='24' cy='24' r='3.5' fill='#fff' fill-opacity='.7'/>")
print('icons written to', os.path.normpath(OUT))
