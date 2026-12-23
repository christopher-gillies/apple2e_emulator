"""Interactive window for './a2 window'."""
import time
from a2 import A2Error, FRAME

HELP = "F2 screenshot   F5 restart   F12 Ctrl-Reset   Left/Right Alt = Open/Solid Apple"


def open_audio(pg, queue):
    """Play samples from queue as they arrive; returns the device, or None without sound."""
    try:
        from pygame._sdl2 import audio, sdl2
        pg.mixer.quit()
        sdl2.init_subsystem(sdl2.INIT_AUDIO)

        def fill(dev, mem):
            n = min(len(mem), len(queue))
            mem[:n] = bytes(queue[:n])
            mem[n:] = bytes(len(mem) - n)
            del queue[:n]
        dev = audio.AudioDevice(devicename=audio.get_audio_device_names(False)[0], iscapture=False, frequency=44100,
                                audioformat=audio.AUDIO_S16, numchannels=1, chunksize=1024, allowed_changes=0,
                                callback=fill)
        dev.pause(0)
        return dev
    except Exception as e:
        print("no sound:", e)
        return None


def show(pg, make, source, frames=None):
    pg.init()
    screen = pg.display.set_mode((1120, 768), pg.RESIZABLE)
    clock = pg.time.Clock()
    pg.key.set_repeat(400, 70)
    print(HELP)
    queue = bytearray()
    dev = open_audio(pg, queue)
    m, stamp, said, n = make(), source.stat().st_mtime, "", 0

    def reload():
        try:
            new = make()
            print("--- reloaded")
            return new
        except A2Error as e:               # keep the old program running until the source is fixed
            print(f"error: {e}")
            return m

    special = {pg.K_LEFT: "{LEFT}", pg.K_RIGHT: "{RIGHT}", pg.K_UP: "{UP}", pg.K_DOWN: "{DOWN}",
               pg.K_BACKSPACE: "{DEL}", pg.K_DELETE: "{DEL}", pg.K_ESCAPE: "{ESC}", pg.K_RETURN: "{RETURN}",
               pg.K_KP_ENTER: "{RETURN}", pg.K_TAB: "{TAB}"}
    while frames is None or n < frames:
        n += 1
        for e in pg.event.get():
            if e.type == pg.QUIT:
                return 0
            if e.type == pg.KEYDOWN:
                if e.key == pg.K_F5:
                    m, said = reload(), ""
                elif e.key == pg.K_F2:
                    name = time.strftime("a2-%Y%m%d-%H%M%S.png")
                    m.screenshot(name)
                    print("wrote", name)
                elif e.key == pg.K_F12:
                    m.reset()
                    m.stop, said = "running", ""
                elif e.key in special:
                    m.type(special[e.key])
                elif e.mod & pg.KMOD_CTRL and pg.K_a <= e.key <= pg.K_z:
                    m.type("{^%s}" % chr(e.key).upper())
                elif 32 <= e.key < 127:
                    # e.unicode is empty while Alt (an Apple key) is held on some systems
                    c = e.unicode if len(e.unicode) == 1 and " " <= e.unicode <= "~" else chr(e.key)
                    m.lib.a2_key(m._p, ord(c))
            elif e.type == pg.MOUSEMOTION:
                m.mouse(*e.rel)
            elif e.type in (pg.MOUSEBUTTONDOWN, pg.MOUSEBUTTONUP) and e.button == 1:
                m.mouse(button=e.type == pg.MOUSEBUTTONDOWN)
        keys = pg.key.get_pressed()
        m.s.akd = any(keys[k] for k in range(32, 127)) or any(keys[k] for k in special)
        m.apples(keys[pg.K_LALT], keys[pg.K_RALT])
        try:
            now = source.stat().st_mtime
        except FileNotFoundError:          # editors replace the file while saving
            now = stamp
        if now != stamp:
            stamp, m, said = now, reload(), ""
        if m.stop == "running":
            m.run(FRAME)
        elif said != m.stop:
            said = m.stop
            print(m.why(), m.regs())
            if m.crashed:
                print(m.trace())
        sound = m.audio()
        if dev and len(queue) < 16384:     # drop sound rather than fall behind
            queue += sound
        sent = m.serial_out()
        if sent:
            print("serial:", sent.hex(" "))
        pg.display.set_caption(f"Apple IIe - {source.name} - {m.why() if m.stop != 'running' else m.cpu}")
        img = pg.image.frombuffer(m.rgb(), (560, 384), "RGB")
        w, h = screen.get_size()
        k = min(w / 560, h / 384)
        size = (int(560 * k), int(384 * k))
        screen.fill((0, 0, 0))
        screen.blit(pg.transform.scale(img, size), ((w - size[0]) // 2, (h - size[1]) // 2))
        pg.display.flip()
        clock.tick(60)
    return 0
