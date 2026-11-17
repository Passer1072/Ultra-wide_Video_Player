"""
Generates the built-in templates (assets/templates/*.uwtpl). Layouts are authored for a reference
venue (walls 1920x1080, centre side areas 960x1080); the app retargets them to the current venue.
Run:  python scripts/gen_templates.py
"""
import json
import re, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'assets', 'templates')
WALL = [1920, 1080]
BAR = [960, 1080]


# ---------------------------------------------------------------------------------------------- helpers
def text(s, x, y, size, color='#FFFFFF', weight=700, font='Noto Sans SC', spacing=0, color2=None, stroke=0, stroke_color='#00000000',
         shadow=0, shadow_color='#00000000', dy=0, vertical=False, enter='fade', in_dur=1.0, loop='none', loop_speed=1.0, loop_amount=0.5,
         name=None, opacity=1.0, w=0, line_height=1.2):
    t = dict(text=s, font=font, size=size, weight=weight, color=color, letter_spacing=spacing, stroke=stroke, stroke_color=stroke_color,
             shadow=shadow, shadow_color=shadow_color, shadow_dx=0, shadow_dy=dy, vertical=vertical, align=1, line_height=line_height)
    if color2:
        t['gradient'] = True
        t['color2'] = color2
    l = dict(type='text', name=name or s.replace('\n', ' ')[:16], x=x, y=y, opacity=opacity, anim_in=enter, in_dur=in_dur,
             loop=loop, loop_speed=loop_speed, loop_amount=loop_amount, text=t)
    if w:
        l['w'] = w
    return l


def image(ref, x, y, w, h, name='图片', enter='fade', in_dur=1.0, loop='none', loop_speed=1.0, loop_amount=0.5, blend='normal', opacity=1.0, fit='contain'):
    return dict(type='image', name=name, asset=ref, x=x, y=y, w=w, h=h, fit=fit, anim_in=enter, in_dur=in_dur, loop=loop,
                loop_speed=loop_speed, loop_amount=loop_amount, blend=blend, opacity=opacity)


def shape(x, y, w, h, color, radius=24, name='卡片', enter='fade', in_dur=0.8, opacity=1.0):
    return dict(type='shape', name=name, x=x, y=y, w=w, h=h, shape_color=color, shape_radius=radius, anim_in=enter, in_dur=in_dur, opacity=opacity)


def effect(kind, params, colors, w=1920, h=1080, blend='screen', opacity=1.0, name='动效'):
    return dict(type='effect', name=name, effect=kind, x=w / 2, y=h / 2, w=w, h=h, fx=params + [0] * (8 - len(params)), fx_colors=colors,
                blend=blend, opacity=opacity)


def bg_image(ref):
    return dict(type='image', asset=ref, fit='cover', c1='#05070D')


def bg_effect(kind, params, colors):
    return dict(type='effect', effect=kind, fx=params + [0] * (8 - len(params)), fx_colors=colors)


def bg_grad(c1, c2, angle=90):
    return dict(type='gradient', c1=c1, c2=c2, angle=angle)


BLUR = dict(type='video_blur', blur_mirror=True)


ROLE_BY_NAME = {'主标题': 'title', '副标题': 'subtitle', '英文': 'english'}


def assign_roles(layers):
    """Content roles: the user's text / logo for a role is carried over when switching templates."""
    for l in layers:
        n = l.get('name') or ''
        if l['type'] == 'image' and l.get('asset') == LOGO:
            l['role'] = 'logo'
        elif n in ROLE_BY_NAME:
            l['role'] = ROLE_BY_NAME[n]
        elif re.match(r'^数据说明 (\d+)$', n):
            l['role'] = 'stat%s_label' % re.match(r'^数据说明 (\d+)$', n).group(1)
        elif re.match(r'^数据 (\d+)$', n):
            l['role'] = 'stat%s' % re.match(r'^数据 (\d+)$', n).group(1)
    texts = [l for l in layers if l['type'] == 'text' and 'role' not in l]
    if texts and not any(l.get('role') == 'title' for l in layers):
        max(texts, key=lambda l: l['text']['size'])['role'] = 'title'
    return layers


def region(bg, layers, ref=WALL):
    return dict(ref=ref, bg=bg, layers=assign_roles(layers))


def tpl(fn, name, cat, desc, palette, regions, link='none', fill=None):
    d = {'format': 'UltraWall template', 'version': 1, 'name': name, 'category': cat, 'description': desc, 'palette': palette,
         'wall_link': link, 'regions': regions}
    if fill:
        d['fill'] = fill
    with open(os.path.join(OUT, fn + '.uwtpl'), 'w', encoding='utf-8') as f:
        json.dump(d, f, ensure_ascii=False, indent=1)


GLOW = dict(shadow=16, shadow_color='#00000099', dy=6)
LOGO = '$logo'


def side_brand(title, subtitle, en, title_style, sub_color='#FFFFFFB3', logo=True, y0=300):
    ls = []
    if logo:
        ls.append(image(LOGO, 960, y0, 240, 240, 'Logo', enter='zoom', in_dur=0.9, loop='breathe', loop_speed=0.4, loop_amount=0.25))
    ls.append(text(title, 960, y0 + 250, 128, **title_style, enter='slide_up', in_dur=1.2, name='主标题'))
    if subtitle:
        ls.append(text(subtitle, 960, y0 + 380, 52, color=sub_color, weight=500, spacing=10, enter='fade', in_dur=1.4, name='副标题'))
    if en:
        ls.append(text(en, 960, y0 + 470, 34, color='#FFFFFF8C', weight=500, font='Inter', spacing=12, enter='fade', in_dur=1.8, name='英文'))
    return ls


# Centre side areas ("中墙左 / 右侧区域", reference 960x1080). Their outer edge is the physical corner between the centre
# wall and a side wall, so they are designed to hide that corner rather than show it:
#   - the base colour is close to the wall next to it (no brightness step exactly at the corner);
#   - the background is an abstract texture (dots, particles, smoke, stars) - never straight horizontal lines, which
#     visibly kink where the wall turns;
#   - the content is vertical and pulled towards the video (x 540 on the left area, 420 on the right one), leaving the
#     corner side free; left and right mirror each other.
BL_X, BR_X = 540, 420


def bars(bg, left_layers, right_layers):
    return {'bar_left': region(dict(bg), left_layers, BAR), 'bar_right': region(dict(bg), right_layers, BAR)}


def vtext(s, x, size, style, enter='slide_down', in_dur=1.2, **kw):
    return text(s, x, 520, size, vertical=True, enter=enter, in_dur=in_dur, **style, **kw)


# ---------------------------------------------------------------------------------------------- templates
def main():
    os.makedirs(OUT, exist_ok=True)
    for f in os.listdir(OUT):
        if f.endswith('.uwtpl'):
            os.remove(os.path.join(OUT, f))

    blue_title = dict(color='#FFFFFF', color2='#9AD8FF', weight=900, spacing=6, **GLOW)
    tpl('01_enterprise_blue', '企业蓝 · 品牌展厅', '企业商务', '深海蓝渐变 + 星光粒子，左墙 Logo 与企业名称，右墙品牌标语，稳重专业。',
        ['#1E4FD8', '#0EA5E9', '#22D3EE', '#050A1A'], {
            'left': region(bg_image('lib:backgrounds/bg_mesh_ocean.jpg'), [
                effect('particles', [0.5, 0.6, 0.3, 0.6], ['#E0F2FE', '#93C5FD', '#FFFFFF', '#02040C'], opacity=0.6),
                *side_brand('企业名称', '欢迎莅临指导', 'WELCOME TO OUR EXHIBITION HALL', blue_title),
                image('lib:decor/dec_divider_white.png', 960, 860, 900, 52, '分隔线', enter='fade', in_dur=2.0, opacity=0.8)]),
            'right': region(bg_image('lib:backgrounds/bg_mesh_ocean.jpg'), [
                effect('particles', [0.5, 0.6, 0.3, 0.6], ['#E0F2FE', '#93C5FD', '#FFFFFF', '#02040C'], opacity=0.6),
                image('lib:decor/dec_hud_corners.png', 960, 540, 1500, 950, '科技角框', enter='zoom', in_dur=1.0, opacity=0.7),
                text('创新 · 引领 · 未来', 960, 470, 110, **blue_title, enter='slide_up', in_dur=1.2, loop='shine', loop_speed=0.5),
                text('INNOVATION LEADS THE FUTURE', 960, 610, 38, color='#FFFFFF99', weight=500, font='Inter', spacing=14, in_dur=1.6)]),
            **bars(bg_effect('plexus', [0.35, 0.5, 0.5, 0.6], ['#93C5FD', '#38BDF8', '#E0F2FE', '#050A1A']),
                   [vtext('诚信 · 创新', BL_X, 96, blue_title)], [vtext('共赢 · 未来', BR_X, 96, blue_title, in_dur=1.4)]),
        })

    tpl('02_future_tech', '未来科技 · 数字地平线', '科技', '霓虹网格地平线 + 全息圆环，青色发光大字；中墙两侧为点阵科技区域。',
        ['#22D3EE', '#38BDF8', '#06243A', '#02060F'], {
            'left': region(bg_image('lib:backgrounds/bg_grid_cyan.jpg'), [
                image('lib:decor/dec_ring_hud.png', 960, 400, 640, 640, '全息圆环', loop='rotate', loop_speed=0.12, blend='screen', opacity=0.9),
                image(LOGO, 960, 400, 200, 200, 'Logo', enter='zoom'),
                text('未来已来', 960, 760, 140, color='#E0FFFF', weight=900, spacing=12, shadow=30, shadow_color='#22D3EEE6', enter='blur', in_dur=1.2, loop='pulse', loop_speed=0.6, loop_amount=0.3),
                text('FUTURE IS NOW', 960, 900, 46, color='#A5F3FC', weight=700, font='Orbitron', spacing=14, in_dur=1.6)]),
            'right': region(bg_image('lib:backgrounds/bg_hex_tech.jpg'), [
                text('智能 · 数字 · 互联', 960, 330, 96, color='#E0FFFF', weight=800, spacing=8, shadow=26, shadow_color='#22D3EECC', enter='typewriter', in_dur=1.8),
                shape(560, 640, 640, 280, '#0EA5E91F', 28, '数据卡片'),
                text('100+', 560, 610, 110, color='#22D3EE', weight=900, font='Orbitron', name='数据 1'),
                text('专利技术', 560, 710, 40, color='#FFFFFFB3', weight=500, name='数据说明 1'),
                shape(1360, 640, 640, 280, '#0EA5E91F', 28, '数据卡片'),
                text('30', 1360, 610, 110, color='#22D3EE', weight=900, font='Orbitron', name='数据 2'),
                text('国家与地区', 1360, 710, 40, color='#FFFFFFB3', weight=500, name='数据说明 2')]),
            'bar_left': region(bg_effect('dot_grid', [0.6, 0.8, 0.5, 0.9], ['#22D3EE', '#38BDF8', '#0EA5E9', '#020611']), [
                image('lib:decor/dec_chevrons.png', 480, 540, 560, 160, '箭头', loop='pulse', loop_speed=0.8, blend='screen')], BAR),
            'bar_right': region(bg_effect('dot_grid', [0.6, 0.8, 0.5, 0.9], ['#22D3EE', '#38BDF8', '#0EA5E9', '#020611']), [
                text('DATA\nDRIVEN', 480, 540, 72, color='#E0FFFF', weight=800, font='Orbitron', spacing=6, shadow=20, shadow_color='#22D3EECC')], BAR),
        })

    gold = dict(color='#FFF3C4', color2='#C8902E', weight=900, spacing=8, **GLOW)
    tpl('03_festive_red', '红金庆典 · 热烈欢迎', '节庆活动', '喜庆红底金色光斑，金字标题配印章与金色分隔线，适合迎宾、年会、开业。',
        ['#DC2626', '#F59E0B', '#FCD34D', '#2A0204'], {
            'left': region(bg_image('lib:backgrounds/bg_bokeh_festive.jpg'), [
                effect('particles', [0.5, 0.7, 0.6, 0.9], ['#FCD34D', '#F59E0B', '#FDE68A', '#0A0603']),
                text('热烈欢迎', 960, 470, 170, **gold, enter='zoom', in_dur=1.0, loop='shine', loop_speed=0.5),
                image('lib:decor/dec_divider_gold.png', 960, 620, 1100, 64, '金色分隔线', in_dur=1.6),
                text('各位领导莅临指导', 960, 730, 64, color='#FDE68A', weight=700, spacing=12, in_dur=1.8)]),
            'right': region(bg_image('lib:backgrounds/bg_bokeh_festive.jpg'), [
                effect('particles', [0.5, 0.7, 0.6, 0.9], ['#FCD34D', '#F59E0B', '#FDE68A', '#0A0603']),
                image('lib:decor/dec_frame_gold.png', 960, 540, 1500, 860, '金色边框', in_dur=1.2, opacity=0.9),
                text('共创辉煌', 960, 500, 150, **gold, enter='slide_up', in_dur=1.2),
                text('携手同行 · 再创佳绩', 960, 660, 56, color='#FDE68A', weight=600, spacing=10, in_dur=1.6),
                image('lib:decor/dec_seal_red.png', 1560, 820, 170, 170, '印章', enter='zoom', in_dur=1.8)]),
            **bars(bg_effect('particles', [0.4, 0.6, 0.5, 0.8], ['#FCD34D', '#F59E0B', '#FDE68A', '#140604']),
                   [vtext('欢聚一堂', BL_X, 110, gold)], [vtext('共庆盛典', BR_X, 110, gold, in_dur=1.4)]),
        })

    tpl('04_ink_guofeng', '水墨国风 · 山水长卷', '文旅国风', '水墨山水与青绿远山，书法竖排标题配朱红印章，适合文化馆、文旅展示。',
        ['#2B2B2B', '#1F4E4A', '#C2302A', '#F2EEE4'], {
            'left': region(bg_image('lib:backgrounds/bg_ink_mountain.jpg'), [
                text('山水有相逢', 520, 470, 150, color='#1A1A1A', weight=400, font='Ma Shan Zheng', vertical=True, enter='fade', in_dur=2.0, shadow=4, shadow_color='#00000022', dy=2),
                image('lib:decor/dec_seal_red.png', 560, 880, 140, 140, '印章', enter='zoom', in_dur=2.4),
                text('一方水土 一方文化', 1380, 860, 44, color='#3F3F3F', weight=400, font='ZCOOL XiaoWei', spacing=10, in_dur=2.6)]),
            'right': region(bg_image('lib:backgrounds/bg_ink_blue.jpg'), [
                image('lib:decor/dec_brush_ink.png', 960, 470, 1200, 300, '笔触', in_dur=1.0, opacity=0.9),
                text('匠心传承', 960, 470, 150, color='#F5F0E6', weight=400, font='Ma Shan Zheng', enter='fade', in_dur=1.6),
                text('传承千年技艺 · 守护文化根脉', 960, 680, 48, color='#1F4E4A', weight=400, font='ZCOOL XiaoWei', spacing=8, in_dur=2.2)]),
            **bars(bg_grad('#F2EEE4', '#E7E0D0', 90),
                   [text('山高水长', BL_X, 480, 120, color='#1A1A1A', weight=400, font='Ma Shan Zheng', vertical=True, enter='fade', in_dur=2.0)],
                   [text('厚德载物', BR_X, 480, 120, color='#1A1A1A', weight=400, font='Ma Shan Zheng', vertical=True, enter='fade', in_dur=2.4),
                    image('lib:decor/dec_seal_red.png', BR_X, 900, 110, 110, '印章', enter='zoom', in_dur=2.8)]),
        })

    tpl('05_luxury_gold', '奢华鎏金 · 盛大开幕', '高端奢华', '金色圣光与流金大理石，鎏金大字 + 衬线英文 + 金色边框，适合发布会、高端品牌。',
        ['#F59E0B', '#FDE68A', '#B45309', '#0F0904'], {
            'left': region(bg_image('lib:backgrounds/bg_rays_gold.jpg'), [
                effect('light_sweep', [0.4, 0.4, 0.6, 0.45], ['#FBBF24', '#FDE68A', '#B45309', '#0A0603'], opacity=0.45),
                image(LOGO, 960, 330, 220, 220, 'Logo', enter='zoom', loop='breathe', loop_speed=0.3, loop_amount=0.2),
                text('盛大开幕', 960, 600, 160, **gold, enter='blur', in_dur=1.4, loop='shine', loop_speed=0.4),
                text('GRAND OPENING', 960, 760, 64, color='#F5E7C6', color2='#C9A35B', weight=700, font='Cinzel', spacing=18, in_dur=1.8)]),
            'right': region(bg_image('lib:backgrounds/bg_fluid_marble.jpg'), [
                image('lib:decor/dec_frame_gold.png', 960, 540, 1400, 800, '金色边框', in_dur=1.2),
                text('尊享 · 典藏', 960, 480, 130, **gold, enter='slide_up', in_dur=1.2),
                text('Exclusive Collection', 960, 640, 54, color='#F5E7C6', weight=700, font='Playfair Display', spacing=4, in_dur=1.6)]),
            **bars(bg_effect('particles', [0.3, 0.5, 0.45, 0.6], ['#FBBF24', '#FDE68A', '#B45309', '#0F0904']),
                   [vtext('臻于至善', BL_X, 104, gold)],
                   [text('PREMIUM', BR_X, 540, 70, color='#F5E7C6', color2='#C9A35B', weight=700, font='Cinzel', spacing=14, in_dur=1.6)]),
        })

    tpl('06_minimal_white', '极简白 · 现代设计', '简约', '浅色简约背景，深色细体文字与细线点缀，干净克制，适合设计、科技与学术展示。',
        ['#FAFAFA', '#E5E7EB', '#111827', '#94A3B8'], {
            'left': region(bg_image('lib:backgrounds/bg_minimal_white.jpg'), [
                image(LOGO, 960, 360, 180, 180, 'Logo', enter='fade', in_dur=1.2),
                text('简约 · 而不简单', 960, 590, 96, color='#111827', weight=300, spacing=16, enter='slide_up', in_dur=1.2),
                shape(960, 690, 120, 4, '#111827', 2, '短线', in_dur=1.6),
                text('LESS IS MORE', 960, 770, 34, color='#6B7280', weight=500, font='Inter', spacing=18, in_dur=1.8)]),
            'right': region(bg_image('lib:backgrounds/bg_minimal_white.jpg'), [
                text('设计改变生活', 960, 500, 96, color='#111827', weight=700, spacing=8, enter='slide_up', in_dur=1.2),
                text('Design for a better life', 960, 620, 44, color='#6B7280', weight=500, font='Playfair Display', in_dur=1.6)]),
            **bars(bg_grad('#F7F7F8', '#ECEEF1', 90),
                   [text('设计', BL_X, 470, 110, color='#111827', weight=300, vertical=True, spacing=30, enter='fade', in_dur=1.4),
                    shape(BL_X, 760, 4, 160, '#111827', 2, '竖线', in_dur=1.8)],
                   [text('DESIGN', BR_X, 520, 60, color='#6B7280', weight=500, font='Inter', spacing=22, in_dur=1.6),
                    shape(BR_X, 600, 120, 4, '#111827', 2, '短线', in_dur=1.8)]),
        })

    ice = dict(color='#FFFFFF', color2='#BFDBFE', weight=800, spacing=10, shadow=14, shadow_color='#1E3A8A99', dy=4)
    tpl('07_starry_dream', '星空梦境 · 探索无限', '沉浸氛围', '深邃星云与飘动星尘，冰晶白标题，营造沉浸宇宙氛围，适合科普、天文、科技馆。',
        ['#1E3A8A', '#7C3AED', '#0EA5E9', '#01020A'], {
            'left': region(bg_image('lib:backgrounds/bg_nebula_blue.jpg'), [
                effect('particles', [0.35, 1.6, 0.25, 0.8], ['#A5F3FC', '#C4B5FD', '#FFFFFF', '#020617']),
                text('探索无限', 960, 480, 150, **ice, enter='blur', in_dur=2.0, loop='float', loop_speed=0.3, loop_amount=0.3),
                text('EXPLORE THE UNIVERSE', 960, 640, 44, color='#C7D2FE', weight=500, font='Inter', spacing=16, in_dur=2.4)]),
            'right': region(bg_image('lib:backgrounds/bg_nebula_warm.jpg'), [
                effect('particles', [0.35, 1.6, 0.25, 0.8], ['#FDE68A', '#F9A8D4', '#FFFFFF', '#020617']),
                image('lib:decor/dec_orb_violet.png', 1300, 360, 600, 600, '光晕', loop='breathe', loop_speed=0.3, blend='screen'),
                text('星辰大海', 960, 600, 140, **ice, enter='fade', in_dur=2.0)]),
            **bars(bg_effect('starfield', [0.3, 0.7, 0.5, 0.8], ['#A5F3FC', '#C4B5FD', '#FFFFFF', '#01020A']),
                   [vtext('仰望星空', BL_X, 104, ice, enter='blur', in_dur=2.0)], [vtext('逐梦苍穹', BR_X, 104, ice, enter='blur', in_dur=2.4)]),
        })

    tpl('08_eco_green', '自然清新 · 绿色生态', '自然生态', '森林绿渐变 + 北境极光，清新白字，适合环保、农业、生态园区展示。',
        ['#059669', '#84CC16', '#14B8A6', '#03110B'], {
            'left': region(bg_image('lib:backgrounds/bg_mesh_forest.jpg'), [
                effect('aurora', [0.4, 0.5, 0.6, 0.6], ['#10B981', '#A3E635', '#06B6D4', '#020B0A'], blend='normal', opacity=0.6),
                image(LOGO, 960, 330, 200, 200, 'Logo', enter='zoom'),
                text('绿色 · 生态 · 未来', 960, 580, 110, color='#FFFFFF', color2='#D9F99D', weight=800, spacing=8, **GLOW, enter='slide_up', in_dur=1.2),
                text('GREEN ECOLOGY FOR A BETTER FUTURE', 960, 720, 36, color='#ECFCCB', weight=500, font='Inter', spacing=12, in_dur=1.6)]),
            'right': region(bg_image('lib:backgrounds/bg_mesh_forest.jpg'), [
                effect('particles', [0.4, 0.6, 0.5, 0.6], ['#D9F99D', '#A7F3D0', '#FFFFFF', '#03110B'], blend='normal', opacity=0.62),  # deep green veil: the bright forest image would wash out the white title,
                text('绿水青山\n就是金山银山', 960, 520, 96, color='#FFFFFF', weight=700, spacing=6, line_height=1.35, **GLOW, enter='fade', in_dur=1.6)]),
            **bars(bg_effect('aurora', [0.35, 0.5, 0.6, 0.6], ['#10B981', '#A3E635', '#06B6D4', '#03110B']),
                   [vtext('生态优先', BL_X, 100, dict(color='#FFFFFF', color2='#D9F99D', weight=800, spacing=12, **GLOW))],
                   [vtext('绿色发展', BR_X, 100, dict(color='#FFFFFF', color2='#D9F99D', weight=800, spacing=12, **GLOW), in_dur=1.4)]),
        })

    neon = dict(color='#F3E8FF', weight=900, spacing=8, shadow=30, shadow_color='#A855F7E6')
    tpl('09_annual_gala', '年度盛典 · 舞台光束', '节庆活动', '舞台追光与彩色光束，霓虹紫光大字 + 海报英文，适合年会、颁奖、发布会。',
        ['#C084FC', '#F472B6', '#60A5FA', '#08040F'], {
            'left': region(bg_image('lib:backgrounds/bg_rays_stage.jpg'), [
                effect('light_sweep', [0.9, 0.9, 0.25, 0.9], ['#C084FC', '#F472B6', '#60A5FA', '#06030C']),
                text('2026', 960, 380, 220, color='#FFFFFF', color2='#E9D5FF', weight=900, font='Bebas Neue', spacing=20, **GLOW, enter='zoom', in_dur=1.0),
                text('年度盛典', 960, 610, 150, **neon, enter='blur', in_dur=1.4, loop='pulse', loop_speed=0.6, loop_amount=0.3),
                text('ANNUAL GALA', 960, 770, 72, color='#FFFFFF', weight=400, font='Bebas Neue', spacing=24, in_dur=1.8)]),
            'right': region(bg_image('lib:backgrounds/bg_bokeh_party.jpg'), [
                effect('particles', [0.6, 0.8, 0.5, 0.8], ['#F472B6', '#60A5FA', '#FBBF24', '#08040F']),
                text('感恩有你 · 一路同行', 960, 480, 100, **neon, enter='slide_up', in_dur=1.2),
                text('THANK YOU FOR BEING WITH US', 960, 620, 40, color='#F5D0FE', weight=500, font='Inter', spacing=12, in_dur=1.6)]),
            **bars(bg_effect('confetti', [0.45, 0.6, 0.5, 0.8], ['#F472B6', '#60A5FA', '#FBBF24', '#08040F']),
                   [vtext('荣耀时刻', BL_X, 108, neon, enter='blur', in_dur=1.4)],
                   [text('CHEERS', BR_X, 540, 110, color='#FFFFFF', weight=400, font='Bebas Neue', spacing=18, shadow=20, shadow_color='#E879F9CC', in_dur=1.6)]),
        })

    teal = dict(color='#0F766E', color2='#0E7490', weight=800, spacing=6)
    tpl('10_health_clean', '医疗健康 · 洁净科技', '医疗学术', '冰川白蓝浅色背景，深青色标题与玻璃数据卡片，适合医疗、生命科学、学术会议。',
        ['#93C5FD', '#E0F2FE', '#0F766E', '#DCE8F5'], {
            'left': region(bg_image('lib:backgrounds/bg_mesh_ice.jpg'), [
                image(LOGO, 960, 330, 200, 200, 'Logo'),
                text('守护健康 · 科技赋能', 960, 580, 100, **teal, enter='slide_up', in_dur=1.2),
                text('HEALTH · TECHNOLOGY · CARE', 960, 710, 36, color='#475569', weight=500, font='Inter', spacing=14, in_dur=1.6)]),
            'right': region(bg_image('lib:backgrounds/bg_mesh_ice.jpg'), [
                shape(560, 540, 640, 380, '#FFFFFFB3', 32, '玻璃卡片'),
                text('98%', 560, 500, 130, color='#0E7490', weight=900, font='Inter', name='数据 1'),
                text('患者满意度', 560, 620, 44, color='#334155', weight=500, name='说明 1'),
                shape(1360, 540, 640, 380, '#FFFFFFB3', 32, '玻璃卡片'),
                text('24h', 1360, 500, 130, color='#0E7490', weight=900, font='Inter', name='数据 2'),
                text('全天候服务', 1360, 620, 44, color='#334155', weight=500, name='说明 2')]),
            **bars(bg_grad('#E6F0FA', '#DCE8F5', 90),
                   [vtext('专业 · 严谨', BL_X, 92, teal)], [vtext('关爱 · 守护', BR_X, 92, teal, in_dur=1.4)]),
        })

    tpl('11_neon_synth', '霓虹潮流 · 赛博之夜', '科技', '霓虹网格与紫粉落日，粉色发光标题与箭头引导，潮流感十足，适合新品、潮玩、电竞。',
        ['#E879F9', '#F472B6', '#2B0A3D', '#0B0420'], {
            'left': region(bg_image('lib:backgrounds/bg_grid_synth.jpg'), [
                text('潮流之夜', 960, 360, 150, color='#FFE4F3', weight=900, spacing=10, shadow=30, shadow_color='#F472B6E6', enter='zoom', in_dur=0.9, loop='pulse', loop_speed=0.7),
                text('NEON NIGHT', 960, 520, 90, color='#FFFFFF', weight=400, font='Bebas Neue', spacing=24, shadow=20, shadow_color='#E879F9CC')]),
            'right': region(bg_image('lib:backgrounds/bg_grid_synth.jpg'), [
                image('lib:decor/dec_chevrons.png', 960, 380, 820, 240, '箭头', loop='pulse', loop_speed=0.9, blend='screen'),
                text('GAME ON', 960, 560, 120, color='#FFFFFF', weight=800, font='Orbitron', spacing=14, shadow=26, shadow_color='#E879F9E6', enter='slide_left', in_dur=1.0)]),
            **bars(bg_effect('dot_grid', [0.6, 0.8, 0.5, 0.9], ['#F472B6', '#E879F9', '#A855F7', '#0B0420']),
                   [image('lib:decor/dec_chevrons.png', BL_X, 540, 520, 150, '箭头', loop='pulse', loop_speed=0.9, blend='screen')],
                   [text('LEVEL\nUP', BR_X, 540, 84, color='#FFFFFF', weight=800, font='Orbitron', spacing=8, shadow=24, shadow_color='#E879F9E6')]),
        }, link='none')

    gold_num = dict(color='#FDE68A', color2='#F59E0B', weight=900, font='Inter')
    tpl('12_data_showcase', '数据大屏 · 成果展示', '企业商务', '深藏青底与玻璃卡片，大号金色数字 + 说明文字，2×2 网格展示关键成果数据。',
        ['#0F1B33', '#F59E0B', '#FDE68A', '#070D1A'], {
            'left': region(bg_image('lib:backgrounds/bg_minimal_navy.jpg'), [
                text('发展成果', 960, 170, 80, color='#FFFFFF', weight=800, spacing=12, enter='fade'),
                *[item for (x, y, num, lab) in ((560, 470, '128亿', '年度营业收入'), (1360, 470, '38%', '同比增长'), (560, 820, '5600+', '员工人数'), (1360, 820, '42', '分支机构'))
                  for item in (shape(x, y, 680, 290, '#FFFFFF14', 28, '卡片'), text(num, x, y - 30, 120, **gold_num, enter='zoom', in_dur=1.0, name=lab + ' 数字'),
                               text(lab, x, y + 80, 40, color='#CBD5E1', weight=500, name=lab))]]),
            'right': region(bg_image('lib:backgrounds/bg_minimal_navy.jpg'), [
                text('核心优势', 960, 170, 80, color='#FFFFFF', weight=800, spacing=12, enter='fade'),
                *[item for (x, y, num, lab) in ((560, 470, '200+', '核心专利'), (1360, 470, 'TOP 10', '行业排名'), (560, 820, '30+', '合作国家'), (1360, 820, '99.9%', '交付准时率'))
                  for item in (shape(x, y, 680, 290, '#FFFFFF14', 28, '卡片'), text(num, x, y - 30, 120, **gold_num, enter='zoom', in_dur=1.0, name=lab + ' 数字'),
                               text(lab, x, y + 80, 40, color='#CBD5E1', weight=500, name=lab))]]),
            **bars(bg_effect('datastream', [0.4, 0.5, 0.5, 0.6], ['#FDE68A', '#F59E0B', '#93C5FD', '#070D1A']),
                   [vtext('数据驱动', BL_X, 100, dict(color='#FFFFFF', color2='#FDE68A', weight=800, spacing=12, **GLOW))],
                   [text('DATA', BR_X, 540, 120, **gold_num, spacing=16, in_dur=1.4)]),
        })

    tpl('13_immersive_blur', '纯沉浸 · 视频模糊延伸', '沉浸氛围', '左右墙与中墙两侧全部显示视频的模糊延伸，叠加轻柔星尘，三面墙与视频浑然一体。',
        ['#3B82F6', '#A855F7', '#06B6D4', '#000000'], {
            'left': region(BLUR, [effect('particles', [0.3, 0.8, 0.4, 0.5], ['#FFFFFF', '#E0F2FE', '#C7D2FE', '#000000'], opacity=0.8)]),
            'right': region(BLUR, [effect('particles', [0.3, 0.8, 0.4, 0.5], ['#FFFFFF', '#E0F2FE', '#C7D2FE', '#000000'], opacity=0.8)]),
            'bar_left': region(BLUR, [], BAR),
            'bar_right': region(BLUR, [], BAR),
        }, fill={'mode': 'blur', 'blur': 0.85, 'brightness': 0.7, 'saturation': 1.25, 'vignette': 0.35})

    tpl('14_center_frames', '中墙边栏 · 信息双翼', '企业商务', '左右墙深海蓝品牌区；中墙两侧区域改为自定义内容，竖排欢迎语与英文，视频居中播放。',
        ['#1E4FD8', '#0EA5E9', '#FFFFFF', '#050A1A'], {
            'left': region(bg_image('lib:backgrounds/bg_silk_blue.jpg'), [
                *side_brand('企业名称', '欢迎莅临指导', None, blue_title)]),
            'right': region(bg_image('lib:backgrounds/bg_silk_blue.jpg'), [
                text('匠心 · 品质 · 服务', 960, 520, 104, **blue_title, enter='slide_up', in_dur=1.2)]),
            'bar_left': region(bg_effect('particles', [0.3, 0.5, 0.35, 0.5], ['#93C5FD', '#38BDF8', '#FFFFFF', '#050A1A']), [
                text('欢迎莅临', 480, 520, 120, color='#FFFFFF', color2='#BFDBFE', weight=800, vertical=True, spacing=16, **GLOW, enter='slide_down', in_dur=1.2)], BAR),
            'bar_right': region(bg_effect('particles', [0.3, 0.5, 0.35, 0.5], ['#93C5FD', '#38BDF8', '#FFFFFF', '#050A1A']), [
                text('WELCOME', 480, 540, 96, color='#FFFFFF', weight=400, font='Bebas Neue', spacing=20, vertical=False, enter='fade', in_dur=1.4, loop='float', loop_speed=0.3, loop_amount=0.3)], BAR),
        })

    # ---- 15-17: built for the new freedom of the video frame (4:3 / portrait video leaves wide side areas) and a few more moods
    amber_title = dict(color='#FFFFFF', color2='#FDE68A', weight=900, spacing=6, **GLOW)
    amber_num = dict(color='#FDE68A', color2='#F59E0B', weight=900, font='Inter')
    tpl('15_gallery_wings', '展陈画廊 · 数据双翼', '企业商务',
        '炭黑底配琥珀细线；左右墙放标题，中墙两侧区域各放两组关键数据。4:3 或竖屏视频居中播放时两侧更宽，正好放下数据。',
        ['#111827', '#F59E0B', '#FDE68A', '#05070D'], {
            'left': region(bg_grad('#0B0F1A', '#1F2937', 90), [
                effect('particles', [0.3, 0.5, 0.3, 0.5], ['#FDE68A', '#F59E0B', '#FFFFFF', '#000000'], opacity=0.45),
                image(LOGO, 960, 300, 220, 220, 'Logo', enter='zoom', in_dur=0.9, loop='breathe', loop_speed=0.4, loop_amount=0.25),
                text('展陈标题', 960, 590, 120, **amber_title, enter='slide_up', in_dur=1.2, name='主标题'),
                text('用数据讲述成果', 960, 720, 50, color='#E5E7EB', weight=500, spacing=10, name='副标题'),
                shape(960, 800, 360, 6, '#F59E0B', 3, '细线', enter='fade', in_dur=1.8),
                text('EXHIBITION · 2026', 960, 880, 32, color='#FFFFFF8C', weight=500, font='Inter', spacing=14, name='英文')]),
            'right': region(bg_grad('#0B0F1A', '#1F2937', 90), [
                effect('particles', [0.3, 0.5, 0.3, 0.5], ['#FDE68A', '#F59E0B', '#FFFFFF', '#000000'], opacity=0.45),
                text('匠心成就卓越', 960, 480, 110, **amber_title, enter='slide_up', in_dur=1.2, loop='shine', loop_speed=0.5),
                text('CRAFTSMANSHIP BUILDS EXCELLENCE', 960, 620, 34, color='#FFFFFF99', weight=500, font='Inter', spacing=12, in_dur=1.6)]),
            'bar_left': region(bg_grad('#0B0F1A', '#111827', 90), [
                text('128亿', 480, 360, 150, **amber_num, enter='zoom', in_dur=1.0, name='数据 1'),
                text('年度营业收入', 480, 500, 44, color='#CBD5E1', weight=500, name='数据说明 1'),
                shape(480, 600, 240, 4, '#F59E0B66', 2, '细线'),
                text('38%', 480, 720, 150, **amber_num, enter='zoom', in_dur=1.2, name='数据 2'),
                text('同比增长', 480, 860, 44, color='#CBD5E1', weight=500, name='数据说明 2')], BAR),
            'bar_right': region(bg_grad('#0B0F1A', '#111827', 90), [
                text('5600+', 480, 360, 150, **amber_num, enter='zoom', in_dur=1.0, name='数据 3'),
                text('员工人数', 480, 500, 44, color='#CBD5E1', weight=500, name='数据说明 3'),
                shape(480, 600, 240, 4, '#F59E0B66', 2, '细线'),
                text('42', 480, 720, 150, **amber_num, enter='zoom', in_dur=1.2, name='数据 4'),
                text('分支机构', 480, 860, 44, color='#CBD5E1', weight=500, name='数据说明 4')], BAR),
        })

    gold_stage = dict(color='#FFF3C4', color2='#E0A93B', weight=900, spacing=8, **GLOW)
    tpl('16_stage_spotlight', '舞台聚光 · 发布盛典', '节庆活动',
        '金色圣光光束与烟雾云海，鎏金大标题配海报英文，两侧区域是紫色烟雾竖排字，适合发布会、颁奖、开幕。',
        ['#F59E0B', '#FDE68A', '#7C3AED', '#06030C'], {
            'left': region(bg_effect('rays', [0.35, 0.7, 0.6, 0.9], ['#FDE68A', '#F59E0B', '#FFFFFF', '#06030C']), [
                image(LOGO, 960, 300, 220, 220, 'Logo', enter='zoom', in_dur=0.9),
                text('盛大开幕', 960, 590, 140, **gold_stage, enter='zoom', in_dur=1.2, loop='shine', loop_speed=0.5, name='主标题'),
                text('GRAND OPENING', 960, 740, 56, color='#FFFFFFCC', weight=400, font='Bebas Neue', spacing=22, name='英文')]),
            'right': region(bg_effect('rays', [0.35, 0.7, 0.6, 0.9], ['#FDE68A', '#F59E0B', '#FFFFFF', '#06030C']), [
                text('共创 · 共享 · 共赢', 960, 520, 100, **gold_stage, enter='slide_up', in_dur=1.2, name='副标题')]),
            'bar_left': region(bg_effect('smoke', [0.3, 0.6, 0.8, 0.7], ['#4C1D95', '#7C3AED', '#C4B5FD', '#05030A']), [
                text('星光璀璨', 480, 520, 110, color='#FFFFFF', color2='#E9D5FF', weight=800, vertical=True, spacing=14, **GLOW, enter='slide_down', in_dur=1.2)], BAR),
            'bar_right': region(bg_effect('smoke', [0.3, 0.6, 0.8, 0.7], ['#4C1D95', '#7C3AED', '#C4B5FD', '#05030A']), [
                text('共襄盛举', 480, 520, 110, color='#FFFFFF', color2='#E9D5FF', weight=800, vertical=True, spacing=14, **GLOW, enter='slide_down', in_dur=1.4)], BAR),
        })

    sea_title = dict(color='#FFFFFF', color2='#BAE6FD', weight=900, spacing=6, **GLOW)
    tpl('17_ocean_ripple', '蔚蓝水波 · 海洋生态', '自然生态',
        '水波涟漪与流光丝带，天蓝到深海的清爽配色，白色渐变标题，适合海洋馆、水务、环保与滨海文旅。',
        ['#38BDF8', '#7DD3FC', '#0EA5E9', '#06223A'], {
            'left': region(bg_effect('ripple', [0.5, 0.6, 0.6, 0.9], ['#38BDF8', '#7DD3FC', '#E0F2FE', '#06223A']), [
                image(LOGO, 960, 300, 220, 220, 'Logo', enter='zoom', in_dur=0.9, loop='breathe', loop_speed=0.4, loop_amount=0.25),
                text('向海而生', 960, 590, 140, **sea_title, enter='slide_up', in_dur=1.2, name='主标题'),
                text('守护蓝色家园', 960, 730, 52, color='#E0F2FE', weight=500, spacing=12, name='副标题'),
                text('PROTECT THE BLUE PLANET', 960, 820, 32, color='#FFFFFF99', weight=500, font='Inter', spacing=14, name='英文')]),
            'right': region(bg_effect('waves', [0.5, 0.6, 0.6, 0.9], ['#38BDF8', '#22D3EE', '#A5F3FC', '#06223A']), [
                text('万物共生', 960, 500, 130, **sea_title, enter='slide_up', in_dur=1.2, loop='float', loop_speed=0.3, loop_amount=0.25)]),
            'bar_left': region(bg_effect('ripple', [0.35, 0.5, 0.6, 0.6], ['#38BDF8', '#7DD3FC', '#E0F2FE', '#06223A']), [
                text('海洋', 480, 520, 120, color='#FFFFFF', color2='#BAE6FD', weight=800, vertical=True, spacing=24, **GLOW, enter='slide_down', in_dur=1.2)], BAR),
            'bar_right': region(bg_effect('ripple', [0.35, 0.5, 0.6, 0.6], ['#38BDF8', '#7DD3FC', '#E0F2FE', '#06223A']), [
                text('OCEAN', 480, 540, 96, color='#FFFFFF', weight=400, font='Bebas Neue', spacing=20, enter='fade', in_dur=1.4, loop='float', loop_speed=0.3, loop_amount=0.3)], BAR),
        })
    # ---- 18-23: more industries. Every one has side areas designed to hide the wall corner (see bars())
    city = dict(color='#E0F2FE', color2='#7DD3FC', weight=900, spacing=8, shadow=24, shadow_color='#0EA5E9CC')
    city_bar = dict(color='#FFFFFF', color2='#BAE6FD', weight=900, spacing=8, shadow=22, shadow_color='#020817F2')
    tpl('18_smart_city', '智慧城市 · 数字孪生', '科技',
        '深蓝底的粒子连线，青蓝发光标题配四组城市数据；两侧区域是点阵纹理和竖排标语，适合规划馆、政务大厅、园区展示。',
        ['#0EA5E9', '#22D3EE', '#1E3A8A', '#020817'], {
            'left': region(bg_effect('plexus', [0.4, 0.6, 0.5, 0.7], ['#38BDF8', '#22D3EE', '#E0F2FE', '#020817']), [
                image(LOGO, 960, 300, 200, 200, 'Logo', enter='zoom'),
                text('智慧城市', 960, 570, 150, **city, enter='blur', in_dur=1.2, name='主标题'),
                text('数字孪生 · 一网统管', 960, 720, 52, color='#BAE6FD', weight=500, spacing=12, name='副标题'),
                text('SMART CITY · DIGITAL TWIN', 960, 820, 34, color='#FFFFFF8C', weight=500, font='Orbitron', spacing=10, name='英文')]),
            'right': region(bg_effect('plexus', [0.4, 0.6, 0.5, 0.7], ['#38BDF8', '#22D3EE', '#E0F2FE', '#020817']), [
                *[item for (x, y, num, lab, i) in ((560, 380, '1200万', '服务人口', 1), (1360, 380, '98.6%', '事项网办率', 2),
                                                   (560, 740, '3.2万', '物联感知点', 3), (1360, 740, '24h', '城市运行监测', 4))
                  for item in (shape(x, y, 660, 280, '#0EA5E91A', 28, '数据卡片'),
                               text(num, x, y - 30, 104, color='#22D3EE', weight=900, font='Orbitron', enter='zoom', in_dur=1.0, name='数据 %d' % i),
                               text(lab, x, y + 70, 40, color='#FFFFFFB3', weight=500, name='数据说明 %d' % i))]]),
            **bars(bg_effect('dot_grid', [0.5, 0.8, 0.35, 0.45], ['#38BDF8', '#22D3EE', '#0EA5E9', '#020817']),
                   [vtext('感知 · 互联', BL_X, 92, city_bar)], [vtext('协同 · 智治', BR_X, 92, city_bar, in_dur=1.4)]),
        })

    leaf = dict(color='#FFFFFF', color2='#A7F3D0', weight=900, spacing=6, **GLOW)
    tpl('19_zero_carbon', '零碳未来 · 新能源', '自然生态',
        '青绿流光丝带与六边形脉冲，白绿渐变标题和减排数据；两侧区域是极光纹理，适合新能源、双碳、环保科技展示。',
        ['#10B981', '#22D3EE', '#A7F3D0', '#021712'], {
            'left': region(bg_effect('waves', [0.45, 0.6, 0.6, 0.8], ['#10B981', '#22D3EE', '#A7F3D0', '#021712']), [
                image(LOGO, 960, 300, 200, 200, 'Logo', enter='zoom', loop='breathe', loop_speed=0.4, loop_amount=0.2),
                text('零碳未来', 960, 580, 150, **leaf, enter='slide_up', in_dur=1.2, name='主标题'),
                text('清洁能源 · 点亮生活', 960, 730, 52, color='#D1FAE5', weight=500, spacing=12, name='副标题'),
                text('NET ZERO · CLEAN ENERGY', 960, 830, 34, color='#FFFFFF8C', weight=500, font='Inter', spacing=14, name='英文')]),
            'right': region(bg_effect('hexgrid', [0.4, 0.6, 0.5, 0.7], ['#10B981', '#22D3EE', '#A7F3D0', '#021712']), [
                shape(560, 540, 640, 380, '#10B9811F', 32, '数据卡片'),
                text('120万吨', 560, 500, 110, color='#6EE7B7', weight=900, font='Inter', enter='zoom', name='数据 1'),
                text('年减排二氧化碳', 560, 620, 42, color='#FFFFFFB3', weight=500, name='数据说明 1'),
                shape(1360, 540, 640, 380, '#10B9811F', 32, '数据卡片'),
                text('85%', 1360, 500, 110, color='#6EE7B7', weight=900, font='Inter', enter='zoom', in_dur=1.2, name='数据 2'),
                text('清洁能源占比', 1360, 620, 42, color='#FFFFFFB3', weight=500, name='数据说明 2')]),
            **bars(bg_effect('aurora', [0.3, 0.5, 0.6, 0.6], ['#10B981', '#22D3EE', '#A7F3D0', '#021712']),
                   [vtext('绿色低碳', BL_X, 100, leaf)], [vtext('循环共生', BR_X, 100, leaf, in_dur=1.4)]),
        })

    bronze = dict(color='#FBF3DC', color2='#C9A35B', weight=700, spacing=10, **GLOW)
    tpl('20_museum_bronze', '文明之光 · 博物典藏', '文旅国风',
        '深褐底色配金色光束与浮尘，书法感标题和衬线英文；两侧区域是暖色浮尘和竖排题字，适合博物馆、纪念馆、非遗展示。',
        ['#C9A35B', '#FBF3DC', '#7C2D12', '#0D0805'], {
            'left': region(bg_effect('rays', [0.25, 0.6, 0.6, 0.7], ['#FDE68A', '#C9A35B', '#FBF3DC', '#0D0805']), [
                text('文明之光', 960, 470, 170, color='#FBF3DC', color2='#C9A35B', weight=400, font='Ma Shan Zheng', enter='blur', in_dur=1.6, name='主标题', **GLOW),
                image('lib:decor/dec_divider_gold.png', 960, 640, 900, 56, '金色分隔线', in_dur=1.8),
                text('典藏千年 · 传承不息', 960, 740, 52, color='#EADBB8', weight=400, font='ZCOOL XiaoWei', spacing=12, name='副标题'),
                text('THE LIGHT OF CIVILIZATION', 960, 840, 34, color='#FFFFFF8C', weight=700, font='Cinzel', spacing=12, name='英文')]),
            'right': region(bg_effect('particles', [0.25, 0.5, 0.45, 0.6], ['#FDE68A', '#C9A35B', '#FBF3DC', '#0D0805']), [
                image('lib:decor/dec_frame_gold.png', 960, 540, 1400, 800, '金色边框', in_dur=1.2, opacity=0.85),
                text('馆藏精品', 960, 460, 120, **bronze, enter='slide_up', in_dur=1.2),
                text('一器一物 · 皆有来处', 960, 620, 50, color='#EADBB8', weight=400, font='ZCOOL XiaoWei', spacing=10, in_dur=1.6)]),
            **bars(bg_effect('particles', [0.2, 0.5, 0.4, 0.5], ['#FDE68A', '#C9A35B', '#FBF3DC', '#0D0805']),
                   [text('观古', BL_X, 480, 130, color='#FBF3DC', color2='#C9A35B', weight=400, font='Ma Shan Zheng', vertical=True, spacing=30, enter='fade', in_dur=2.0, **GLOW)],
                   [text('知今', BR_X, 480, 130, color='#FBF3DC', color2='#C9A35B', weight=400, font='Ma Shan Zheng', vertical=True, spacing=30, enter='fade', in_dur=2.4, **GLOW),
                    image('lib:decor/dec_seal_red.png', BR_X, 880, 110, 110, '印章', enter='zoom', in_dur=2.8)]),
        })

    campus = dict(color='#FFFFFF', color2='#FDE68A', weight=900, spacing=8, **GLOW)
    tpl('21_campus_honor', '学府荣光 · 校史馆', '医疗学术',
        '藏蓝底色配金色星光，校名、校训和办学数据；两侧区域是星尘纹理与竖排校训，适合校史馆、院系展厅、学术会议。',
        ['#1E3A8A', '#FDE68A', '#F59E0B', '#060B1F'], {
            'left': region(bg_image('lib:backgrounds/bg_mesh_royal.jpg'), [
                effect('particles', [0.3, 0.6, 0.3, 0.6], ['#FDE68A', '#FFFFFF', '#93C5FD', '#060B1F'], opacity=0.55),
                image(LOGO, 960, 300, 220, 220, 'Logo', enter='zoom', in_dur=0.9),
                text('学校名称', 960, 570, 130, **campus, enter='slide_up', in_dur=1.2, name='主标题'),
                text('厚德 · 博学 · 笃行 · 致远', 960, 710, 52, color='#E0E7FF', weight=500, spacing=10, name='副标题'),
                text('SINCE 1952', 960, 810, 36, color='#FFFFFF8C', weight=700, font='Cinzel', spacing=16, name='英文')]),
            'right': region(bg_image('lib:backgrounds/bg_mesh_royal.jpg'), [
                effect('particles', [0.3, 0.6, 0.3, 0.6], ['#FDE68A', '#FFFFFF', '#93C5FD', '#060B1F'], opacity=0.55),
                text('办学成就', 960, 200, 76, color='#FFFFFF', weight=800, spacing=12),
                *[item for (x, num, lab, i) in ((480, '70年', '办学历史', 1), (960, '12万', '校友遍天下', 2), (1440, '36个', '一流专业', 3))
                  for item in (shape(x, 600, 420, 420, '#FFFFFF12', 32, '数据卡片'),
                               text(num, x, 560, 104, color='#FDE68A', color2='#F59E0B', weight=900, font='Inter', enter='zoom', in_dur=1.0, name='数据 %d' % i),
                               text(lab, x, 690, 40, color='#CBD5E1', weight=500, name='数据说明 %d' % i))]]),
            **bars(bg_effect('particles', [0.25, 0.6, 0.35, 0.6], ['#FDE68A', '#FFFFFF', '#93C5FD', '#0C1030']),
                   [vtext('明德至善', BL_X, 104, campus)], [vtext('博学笃行', BR_X, 104, campus, in_dur=1.4)]),
        })

    speed = dict(color='#FFFFFF', color2='#FCA5A5', weight=900, spacing=10, shadow=26, shadow_color='#EF4444CC')
    tpl('22_auto_speed', '速度美学 · 新品发布', '高端奢华',
        '碳黑底色配红色扫光，硬朗的大字和海报体英文；两侧区域是暗红扫光与箭头，适合汽车、电子产品、运动品牌的新品发布。',
        ['#EF4444', '#F97316', '#FCA5A5', '#070707'], {
            'left': region(bg_effect('light_sweep', [0.6, 0.4, 0.35, 0.5], ['#EF4444', '#F97316', '#7F1D1D', '#070707']), [
                image(LOGO, 960, 290, 200, 200, 'Logo', enter='zoom', in_dur=0.8),
                text('为速度而生', 960, 560, 150, **speed, enter='slide_left', in_dur=0.9, name='主标题'),
                text('BORN FOR SPEED', 960, 730, 90, color='#FFFFFF', weight=400, font='Bebas Neue', spacing=26, name='英文'),
                shape(960, 830, 520, 6, '#EF4444', 3, '红线', enter='fade', in_dur=1.6)]),
            'right': region(bg_effect('light_sweep', [0.6, 0.4, 0.35, 0.5], ['#EF4444', '#F97316', '#7F1D1D', '#070707']), [
                *[item for (x, num, lab, i) in ((480, '3.2s', '百公里加速', 1), (960, '720km', '续航里程', 2), (1440, '800V', '高压快充', 3))
                  for item in (text(num, x, 470, 88, color='#FFFFFF', weight=800, font='Orbitron', enter='zoom', in_dur=1.0, name='数据 %d' % i),
                               shape(x, 580, 200, 4, '#EF4444', 2, '红线'),
                               text(lab, x, 650, 42, color='#D4D4D8', weight=500, name='数据说明 %d' % i))]]),
            **bars(bg_effect('light_sweep', [0.5, 0.4, 0.4, 0.5], ['#B91C1C', '#EF4444', '#450A0A', '#070707']),
                   [vtext('全新登场', BL_X, 100, speed, enter='blur', in_dur=1.0)],
                   [text('NEW', BR_X, 540, 150, color='#FFFFFF', weight=400, font='Bebas Neue', spacing=24, shadow=22, shadow_color='#EF4444CC', in_dur=1.2)]),
        })

    champagne = dict(color='#3F2E1E', color2='#8A6A3F', weight=700, spacing=10)
    tpl('23_ideal_living', '理想生活 · 臻品人居', '高端奢华',
        '香槟米色的浅色背景，深棕衬线标题与细金线，安静克制；两侧区域是同色渐变和竖排短句，适合地产、家居、酒店、文旅度假。',
        ['#F3E9DA', '#C9A35B', '#8A6A3F', '#3F2E1E'], {
            'left': region(bg_image('lib:backgrounds/bg_mesh_sand.jpg'), [
                image(LOGO, 960, 320, 190, 190, 'Logo', enter='fade', in_dur=1.2),
                text('理想生活', 960, 570, 130, **champagne, enter='slide_up', in_dur=1.3, name='主标题'),
                shape(960, 680, 160, 4, '#C9A35B', 2, '金线', in_dur=1.8),
                text('The Art of Living', 960, 770, 50, color='#8A6A3F', weight=700, font='Playfair Display', spacing=4, name='英文')]),
            'right': region(bg_image('lib:backgrounds/bg_mesh_sand.jpg'), [
                text('一处院落 · 半城山水', 960, 480, 96, **champagne, enter='slide_up', in_dur=1.3, name='副标题'),
                text('与自然为邻，以匠心筑家', 960, 620, 46, color='#6B5640', weight=500, spacing=10, in_dur=1.7)]),
            **bars(bg_grad('#F1E6D4', '#E8DAC3', 90),
                   [text('宁静', BL_X, 470, 110, color='#3F2E1E', weight=400, font='ZCOOL XiaoWei', vertical=True, spacing=30, enter='fade', in_dur=1.6),
                    shape(BL_X, 760, 4, 150, '#C9A35B', 2, '金线', in_dur=2.0)],
                   [text('致远', BR_X, 470, 110, color='#3F2E1E', weight=400, font='ZCOOL XiaoWei', vertical=True, spacing=30, enter='fade', in_dur=1.9),
                    shape(BR_X, 760, 4, 150, '#C9A35B', 2, '金线', in_dur=2.3)]),
        })
    print('templates:', len([f for f in os.listdir(OUT) if f.endswith('.uwtpl')]))


if __name__ == '__main__':
    main()
