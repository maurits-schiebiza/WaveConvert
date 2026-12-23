#include "Engine.h"
using Box = Rectangle<int>;
const Colour white(0xfff6f6f6), ink(0xff101010), dim(0xffb5b5b5), tile(0xff222222), line(0xff343434);
static Font face(float h, bool bold = false, bool mono = false) {
    return Font(FontOptions(mono ? "Consolas" : "Segoe UI", h, bold ? Font::bold : Font::plain));
}
struct Workspace : Component, private Timer, public TooltipClient {
    Sampler &s;
    int tool = 0;
    double revealStart=0,loadingStart=0;
    bool wasLoading=false;
    int snapOrigin=0;
    void autoTrim(){
        if(!n())return;
        auto& t=*s.src.t;
        range(t.firstSound,t.afterSound,true);
        {SpinLock::ScopedLockType guard(s.gate);s.beatOrigin=t.firstSound;s.pos=t.firstSound;}
        view(0,n());
        if(!t.firstSound&&t.afterSound==n())s.status="No leading or trailing silence detected.";
    }
    bool kit=false,warpDrag=false;
    void loadHit(int row){
        chooser=std::make_unique<FileChooser>("Choose a drum hit",File(),"*.wav;*.aiff;*.flac");
        chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,
          [safe=SafePointer<Workspace>(this),row](const FileChooser& c){
            if(!safe || c.getResult()==File())return;
            Buf tmp; double rate=0;
            if(!readAudio(c.getResult(),tmp,rate,500000)){
                safe->s.status="Choose a short WAV, AIFF or FLAC hit.";return;
            }
            auto &state=safe->s;
            SpinLock::ScopedLockType lock(state.gate);
            std::swap(state.rhythm.sounds[row],tmp);
            state.rhythm.hz[row]=rate;
        });
    }
    void clickMenu() {
        PopupMenu m;
        m.addItem(7,"Click",true,!s.rhythm.drums);
        m.addItem(8,"Drums and pattern editor",true,s.rhythm.drums);
        m.addSectionHeader("Click level");
        for (int i = 0; i < 3; i++)
            m.addItem(i + 1, StringArray{"Soft", "Medium", "Loud"}[i], true, s.clickLevel == i);
        m.addSeparator();
        m.addItem(4, "Accent first beat (4/4)", true, s.accent.load());
        m.addItem(5, "Set downbeat at selection start");
        m.addItem(6, "Reset downbeat to track start");
        m.showMenuAsync(PopupMenu::Options(), [safe = SafePointer<Workspace>(this)](int id) {
            if (!safe || !id)
                return;
            auto &engine = safe->s;
            if(id==7 || id==8){
                SpinLock::ScopedLockType lock(engine.gate);
                engine.rhythm.drums=safe->kit=id==8;
                engine.clickOn=true;
            }else if (id <= 3)
                engine.clickLevel = id - 1;
            else if (id == 4)
                engine.accent = !engine.accent.load();
            else
                engine.beatOrigin = id == 5 ? safe->current().a : 0;
        });
    }
    bool importing = false, settings = false;
    void gridMenu() {
        PopupMenu m;
        m.addItem(1, "Half BPM");
        m.addItem(2, "Double BPM");
        m.addItem(3, "Use host tempo", s.hostTempo > 0, s.followHost.load());
        m.addSeparator();
        for (int i = 0; i < 3; i++)
            m.addItem(4 + i, StringArray{"Grid off", "Snap to beats", "Snap to bars"}[i], true, grid == i);
        m.addItem(7, "Set downbeat at selection start");
        m.showMenuAsync(PopupMenu::Options(), [safe = SafePointer<Workspace>(this)](int id) {
            if (!safe || !id || !safe->n())
                return;
            if (id <= 2)
                safe->assign(4, safe->tempo() * (id == 1 ? .5 : 2.));
            else if (id == 3)
                safe->s.followHost = !safe->s.followHost.load();
            else if (id <= 6)
                safe->grid = id - 4;
            else {
                safe->s.beatOrigin = safe->current().a;
                if (!safe->grid)
                    safe->grid = 1;
            }
        });
    }
    TextEditor link, entry;
    TooltipWindow tips{this, 600};
    std::unique_ptr<FileChooser> chooser;
    struct Hit {
        Box rect;
        String hint;
        std::function<void()> action;
        int param = -1;
    };
    std::vector<Hit> controls;
    std::vector<Edit> undo;
    std::weak_ptr<Track> seen;
    std::weak_ptr<Layers> previousLayers;
    Box ruler{26, 144, 848, 24}, wave{26, 168, 848, 139}, nav{26, 316, 848, 36};
    int left = 0, span = 0, anchor = 0, navLeft = 0, param = -1, editing = -1, grid = 0;
    double initial = 0, tab = 0;
    Box dragBounds;
    int dragPixels = 0, gainAxis = 0;
    static int precisionZone(Box r, int x) {
        return jlimit(0, 2, (x - r.getX()) * 3 / jmax(1, r.getWidth()));
    }
    bool zero = false, mouseHeld = false;
    int scrubResume = 0, lastDragY = 0;
    int dragStemIndex = -1;
    Edit before;
    enum Mode {
        idle,
        newRange,
        edgeA,
        edgeB,
        seek,
        moveRange,
        pan,
        scroll,
        slide,
        adjust,
        dragFile,
        dragStem,
        fadeL,
        fadeR
    } mode = idle;
    float peaks[848]{}, overview[848]{}, renderPeaks[848]{};
    const Render *shown = nullptr;
    void refreshRender() {
        shown = s.rendered.get();
        if (!shown || !span || shown->envelope.empty())
            return;
        auto &env = shown->envelope;
        auto e = current();
        for (int i = 0; i < 848; ++i) {
            auto bin = [&](int x) {
                double fraction = double(frame(x) - e.a) / e.length();
                return jlimit(0, int(env.size()) - 1, int(fraction * env.size()));
            };
            int lo = bin(26 + i), hi = bin(27 + i);
            renderPeaks[i] = *std::max_element(env.begin() + lo, env.begin() + hi + 1);
        }
    }
    int n() const { return s.size(); }
    Edit current() const { return s.src.edit; }
    int pixel(int frame) const { return 26 + roundToInt((frame - left) * 848. / jmax(1, span)); }
    int frame(int x) const { return left + roundToInt(jlimit(0., 1., (x - 26) / 848.) * span); }
    int point(int x) const { return roundToInt(jlimit(0., 1., (x - 26) / 848.) * n()); }
    double tempo() const { return s.gridTempo(); }
    double beat() const { return s.rate() * 60 / jmax(1., tempo()); }
    int snap(int v) const {
        if (grid) {
            const int origin = mouseHeld?snapOrigin:s.beatOrigin.load();
            double step = beat() * (grid == 2 ? 4 : 1);
            v = jlimit(0, n(), origin + roundToInt(std::round((v - origin) / step) * step));
        }
        if (!zero || v <= 0 || v >= n())
            return v;
        auto p = s.src.t->audio.getReadPointer(0);
        for (int i = 0; i < jmin(512, int(s.rate() * .006)); ++i)
            for (int z : {v - i, v + i})
                if (z > 0 && z < n() && p[z] * p[z - 1] <= 0)
                    return z;
        return v;
    }
    void view(int from, int width) {
        if (!n())
            return;
        shown = nullptr;
        span = jlimit(jmin(64, n()), n(), width);
        left = jlimit(0, n() - span, from);
        for (int i = 0; i < 848; i++) {
            int a = int(i * double(span) / 848), b = int((i + 1) * double(span) / 848);
            peaks[i] = span == n() ? overview[i] : s.src.t->audio.getMagnitude(left + a, jmax(1, b - a));
        }
    }
    void sync() {
        if (seen.lock() != s.src.t) {
            seen = s.src.t;
            revealStart=Time::getMillisecondCounterHiRes();
            importing = false;
            settings = false;
            tool = 0;
            undo.clear();
            grid = 0;
            mode = idle;
            for (int i = 0; i < 848; ++i) {
                int a = int(i * double(n()) / 848), b = int((i + 1) * double(n()) / 848);
                overview[i] = s.src.t->audio.getMagnitude(a, jmax(1, b - a));
            }
            view(0, n());
        }
        if (previousLayers.lock() != s.src.layers) {
            previousLayers = s.src.layers;
            settings = false;
            undo.clear();
        }
    }
    void timerCallback() override {
        if (mHeld && !KeyPress::isKeyCurrentlyDown('M'))
            mHeld = false;
        if (spaceDown && !KeyPress::isKeyCurrentlyDown(KeyPress::spaceKey))
            spaceDown = false;
        sync();
        link.setVisible((!n() || importing) && !s.loading && !s.separating);
        tab += .26 * ((s.split ? 1. : 0.) - tab);
        if (!mouseHeld) {
            s.prepareDrag();
            s.prepareStemFiles();
        }
        repaint();
    }
    Workspace(Sampler &owner) : s(owner) {
        setSize(900, 690);
        setWantsKeyboardFocus(true);
        tab = s.split ? 1 : 0;
        for (auto *field : {&link, &entry}) {
            addChildComponent(*field);
            field->setFont(face(16));
            field->setColour(TextEditor::backgroundColourId, ink);
            field->setColour(TextEditor::outlineColourId, Colours::transparentBlack);
            field->setColour(TextEditor::focusedOutlineColourId, line);
            field->setColour(TextEditor::highlightColourId, Colour(0xff525252));
            field->setColour(TextEditor::textColourId, white);
            field->setIndents(8, 7);
            field->onEscapeKey = [this] {
                entry.setVisible(false);
                importing = false;
                grabKeyboardFocus();
            };
        }
        link.setTextToShowWhenEmpty("Paste a YouTube link", dim);
        link.setBounds(27, 81, 532, 39);
        link.setIndents(10,0);
        link.setJustification(Justification::centredLeft);
        link.setVisible(true);
        link.onReturnKey = [this] { importURL(); };
        entry.onReturnKey = [this] { commit(); };
        entry.onFocusLost = [this] { entry.setVisible(false); };
        entry.setSelectAllWhenFocused(true);
        sync();
        startTimerHz(45);
    }
    ~Workspace() override {
        stopTimer();
        entry.onFocusLost = nullptr;
    }
    void importURL() {
        auto url = link.getText().trim();
        if (url.isNotEmpty()) {
            grabKeyboardFocus();
            s.load(url, {});
        }
    }
    void choose(bool directory) {
        if (s.loading || (!directory && s.separating))
            return;
        chooser = std::make_unique<FileChooser>(directory ? "Export folder" : "Open audio", s.folder,
                                                directory ? "*" : "*.wav;*.mp3;*.aiff;*.aif;*.flac;*.ogg");
        chooser->launchAsync(FileBrowserComponent::openMode |
                                 (directory ? FileBrowserComponent::canSelectDirectories
                                            : FileBrowserComponent::canSelectFiles),
                             [safe = SafePointer<Workspace>(this), directory](const FileChooser &c) {
                                 if (!safe || c.getResult() == File())
                                     return;
                                 if (directory)
                                     safe->s.chooseFolder(c.getResult());
                                 else
                                     safe->s.load({}, c.getResult());
                             });
    }
    void recent() {
        PopupMenu menu;
        auto list = Sampler::recent();
        int i = 0;
        for (auto item : list)
            menu.addItem(++i, item["name"].toString().substring(0, 40) + "   " + item["estimate"].toString());
        if (!i)
            menu.addItem(99, "No recent imports", false);
        else {
            menu.addSeparator();
            menu.addItem(100, "Clear recent list");
        }
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(
                               localAreaToGlobal(Box(790, 49, 80, 2))),
                           [safe = SafePointer<Workspace>(this), list](int id) {
                               if (!safe || !id)
                                   return;
                               if (id == 100) {
                                   Sampler::recentFile().deleteFile();
                                   return;
                               }
                               auto path = list[id - 1]["source"].toString();
                               if (File::isAbsolutePath(path))
                                   safe->s.load({}, File(path));
                               else {
                                   safe->link.setText(path);
                                   safe->importURL();
                               }
                           });
    }
    void remember(Edit e) {
        if (undo.size() >= 60)
            undo.erase(undo.begin());
        undo.push_back(e);
    }
    void change(Edit e) {
        if (n()) {
            remember(current());
            s.setEdit(e);
        }
    }
    void range(int a, int b, bool history = false) {
        if (!n() || a == b)
            return;
        auto e = current();
        e.a = jmin(a, b);
        e.b = jmax(a, b);
        if (history)
            change(e);
        else
            s.setEdit(e);
    }
    void cue(int v) {
        if (!n())
            return;
        auto e = current();
        if (v < e.a || v >= e.b)
            range(0, n(), true);
        SpinLock::ScopedLockType guard(s.gate);
        s.pos = jlimit(0, n() - 1, v);
    }
    void scrub(int f) {
        auto e = current();
        if (f < e.a || f >= e.b)
            range(0, n(), true);
        SpinLock::ScopedLockType guard(s.gate);
        s.pos = jlimit(0, n() - 1, f);
        s.playing = true;
    }
    void transport() {
        if (!n())
            return;
        SpinLock::ScopedLockType guard(s.gate);
        s.playing = !s.playing;
        if (!s.playing || s.pos >= s.src.edit.b)
            s.pos = s.src.edit.a;
    }
    bool spaceDown = false, mHeld = false;
    bool keyStateChanged(bool) override {
        if (!KeyPress::isKeyCurrentlyDown(KeyPress::spaceKey))
            spaceDown = false;
        return false;
    }
    void focusLost(FocusChangeType) override { spaceDown = false; }
    bool keyPressed(const KeyPress &key) override {
        if(s.loading)return false;
        if (link.hasKeyboardFocus(true) || entry.hasKeyboardFocus(true))
            return false;
        if (key.getKeyCode() == 'M' && key.getModifiers().isAnyModifierKeyDown() == false && n()) {
            if (!mHeld)
                s.clickOn = !s.clickOn.load();
            mHeld = true;
            return true;
        }
        if (key.getKeyCode() == KeyPress::spaceKey) {
            if (!spaceDown)
                transport();
            spaceDown = true;
            return true;
        }
        if (key.getKeyCode() == KeyPress::escapeKey) {
            range(0, n(), true);
            return true;
        }
        if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'Z') {
            if (!undo.empty()) {
                s.setEdit(undo.back());
                undo.pop_back();
            }
            return true;
        }
        return false;
    }
    double value(int id) {
        auto e = current();
        switch (id) {
        case 0:
            return e.a / s.rate();
        case 1:
            return e.b / s.rate();
        case 2:
            return e.length() / s.rate();
        case 3:
            return s.monitor * 100;
        case 4:
            return tempo();
        case 5:
            return e.pitch;
        case 6:
            return e.speed * 100;
        case 7:
            return 1000. * e.in / s.rate();
        case 8:
            return 1000. * e.out / s.rate();
        case 9: {
            SpinLock::ScopedLockType guard(s.gate);
            return s.pos / s.rate();
        }
        default:
            return e.db[id - 10];
        }
    }
    void assign(int id, double v) {
        if (!n() || !std::isfinite(v))
            return;
        v = jlimit(-100., 100000., v);
        auto e = current();
        int f = roundToInt(jlimit(0., double(n()), v * s.rate()));
        switch (id) {
        case 0:
            e.a = jmin(e.b - 1, f);
            break;
        case 1:
            e.b = jmax(e.a + 1, f);
            break;
        case 2:
            e.b = jlimit(e.a + 1, n(), e.a + f);
            break;
        case 3: {
            SpinLock::ScopedLockType guard(s.gate);
            s.monitor = float(jlimit(0., 100., v) * .01);
            return;
        }
        case 4:
            s.manualTempo = std::round(jlimit(30., 400., v) * 100.) / 100.;
            s.followHost = false;
            return;
        case 5:
            e.pitch = roundToInt(jlimit(-12., 12., v));
            break;
        case 6:
            e.speed = jlimit(50., 200., v) / 100.;
            break;
        case 7:
            e.in = roundToInt(v * .001 * s.rate());
            break;
        case 8:
            e.out = roundToInt(v * .001 * s.rate());
            break;
        case 9:
            cue(f);
            return;
        default:
            e.db[id - 10] = float(jlimit(-60., 6., v));
            e.mix = true;
            break;
        }
        s.setEdit(e);
    }
    void commit() {
        auto t = entry.getText().trim().replaceCharacter(',', '.');
        if (t.isNotEmpty() && t.containsOnly("-0123456789.:")) {
            double v = t.getDoubleValue();
            if (t.containsChar(':'))
                v = 60 * v + t.fromLastOccurrenceOf(":", false, false).getDoubleValue();
            remember(current());
            assign(editing, v);
        }
        entry.setVisible(false);
        grabKeyboardFocus();
    }
    Hit *find(Point<int> p) {
        for (auto &h : controls)
            if (h.rect.contains(p))
                return &h;
        return nullptr;
    }
    String getTooltip() override {
        auto p = getMouseXYRelative();
        if (auto h = find(p))
            return h->hint;
        if (nav.contains(p))
            return "Drag top to move selection, bottom to scroll";
        if (ruler.contains(p))
            return "Drag to seek";
        if (wave.contains(p))
            return "Click to seek, drag to select, Shift-drag to move, scroll to zoom";
        return {};
    }
    void mouseMove(const MouseEvent &e) override {
        auto cursor = MouseCursor::NormalCursor;
        if (auto h = find(e.getPosition()))
            cursor = h->param >= 0 ? MouseCursor::UpDownResizeCursor : MouseCursor::PointingHandCursor;
        else if (n() && wave.contains(e.getPosition()))
            cursor = jmin(std::abs(pixel(current().a) - e.x), std::abs(pixel(current().b) - e.x)) < 9
                         ? MouseCursor::LeftRightResizeCursor
                         : MouseCursor::CrosshairCursor;
        else if (nav.contains(e.getPosition()) || ruler.contains(e.getPosition()))
            cursor = MouseCursor::DraggingHandCursor;
        setMouseCursor(cursor);
    }
    void mouseWheelMove(const MouseEvent &e, const MouseWheelDetails &d) override {
        if (auto h = find(e.getPosition()); h && h->param == 4 && d.deltaY != 0) {
            const int zone = jmin(2, precisionZone(h->rect, e.x) + int(e.mods.isShiftDown()));
            assign(4, tempo() + (d.deltaY > 0 ? 1. : -1.) * std::pow(.1, zone));
            return;
        }
        if (!n() || !span || mode != idle ||
            (!wave.contains(e.getPosition()) && !ruler.contains(e.getPosition())))
            return;
        if (e.mods.isShiftDown() || std::abs(d.deltaX) > std::abs(d.deltaY)) {
            view(left - roundToInt(span * .4 * (d.deltaX != 0 ? d.deltaX : d.deltaY)), span);
            return;
        }
        int width =
            jlimit(jmin(64, n()), n(), roundToInt(span * std::pow(2., -jlimit(-1., 1., d.deltaY * 3.))));
        view(frame(e.x) - roundToInt((e.x - 26) * double(width) / 848.), width);
    }
    void mouseDown(const MouseEvent &e) override {
        grabKeyboardFocus();
        sync();
        mode = idle;
        before = current();
        snapOrigin=s.beatOrigin.load();
        mouseHeld = true;
        if (auto h = find(e.getPosition())) {
            if (h->param >= 0 && n()) {
                param = h->param;
                dragBounds = h->rect;
                dragPixels = 0;
                gainAxis = 0;
                if (param >= 10) {
                    dragBounds = dragBounds.withLeft(441);
                    if (e.x >= 441) gainAxis = 1;
                }
                initial = value(param);
                lastDragY = e.y;
                if (e.getNumberOfClicks() > 1) {
                    editing = param;
                    entry.setBounds(h->rect.withSizeKeepingCentre(jmax(100, h->rect.getWidth()), 32)
                                        .constrainedWithin(getLocalBounds()));
                    entry.setText(param <= 2 || param == 9 ? clockText(initial) : String(initial, 2));
                    entry.setVisible(true);
                    entry.toFront(true);
                    entry.grabKeyboardFocus();
                    entry.selectAll();
                } else
                    mode = adjust;
            } else if (h->action) {
                auto action = h->action;
                action();
            }
            return;
        }
        if (!n())
            return;
        if (nav.contains(e.getPosition())) {
            int p = point(e.x);
            if (e.y < nav.getCentreY() && p >= before.a && p < before.b && before.length() < n()) {
                mode = slide;
                anchor = p;
                navLeft = left;
            } else {
                mode = scroll;
                anchor = p >= left && p <= left + span ? p - left : span / 2;
                view(p - anchor, span);
            }
            return;
        }
        if (ruler.contains(e.getPosition())) {
            mode = seek;
            {
                SpinLock::ScopedLockType guard(s.gate);
                scrubResume = s.playing;
            }
            scrub(frame(e.x));
            return;
        }
        if (!wave.contains(e.getPosition()))
            return;
        if (e.mods.isAltDown() && s.rendered) {
            mode = dragFile;
            return;
        }
        if (e.getNumberOfClicks() > 1) {
            range(0, n(), true);
            view(0, n());
            return;
        }
        anchor = frame(e.x);
        int l = std::abs(pixel(before.a) - e.x), r = std::abs(pixel(before.b) - e.x);
        if (e.mods.isMiddleButtonDown()) {
            mode = pan;
            anchor = left;
        } else if (e.mods.isShiftDown() && anchor >= before.a && anchor <= before.b)
            mode = moveRange;
        else if (e.y < 188 && std::abs(pixel(before.a + before.in) - e.x - 10) < 7)
            mode = fadeL;
        else if (e.y < 188 && std::abs(pixel(before.b - before.out) - e.x + 10) < 7)
            mode = fadeR;
        else if (jmin(l, r) <= 8)
            mode = l < r ? edgeA : edgeB;
        else
            mode = newRange;
    }
    void mouseDrag(const MouseEvent &e) override {
        if(warpDrag){
            auto edit=current();edit.warp=jlimit(25,75,25+roundToInt((e.x-742)*.4));
            s.setEdit(edit);return;
        }
        if (!n() || mode == idle)
            return;
        int f = frame(e.x);
        switch (mode) {
        case adjust: {
            if (param >= 10 && gainAxis == 0) {
                if (e.getDistanceFromDragStart() < 3) break;
                gainAxis = std::abs(e.getDistanceFromDragStartX()) > std::abs(e.getDistanceFromDragStartY()) ? 2 : 1;
            }
            if (param >= 10 && gainAxis == 2) {
                assign(param, 66. * (e.x - 235) / 198. - 60);
                break;
            }
            int zone = jmin(2, precisionZone(dragBounds, e.x) + int(e.mods.isShiftDown()));
            const bool timeField = param <= 2 || param == 9;
            const int pixels = param == 5 ? (8 << zone) : param == 3 ? (3 << zone) : 6;
            const double step = (param == 5 || param == 3) ? 1. :
                                (timeField ? .1 : (param == 7 || param == 8) ? 10. : 1.) * std::pow(.1, zone);
            dragPixels += lastDragY - e.y;
            lastDragY = e.y;
            int ticks = dragPixels / pixels;
            if (ticks) {
                dragPixels %= pixels;
                assign(param, initial + ticks * step);
                initial = value(param);
            }
            break;
        }
        case seek:
            scrub(f);
            break;
        case scroll:
            view(point(e.x) - anchor, span);
            break;
        case pan:
            view(anchor - roundToInt(e.getDistanceFromDragStartX() * double(span) / 848), span);
            break;
        case edgeA:
            range(jmin(before.b - 1, snap(f)), before.b);
            break;
        case edgeB:
            range(before.a, jmax(before.a + 1, snap(f)));
            break;
        case fadeL:
            assign(7, (frame(e.x - 10) - before.a) * 1000. / s.rate());
            break;
        case fadeR:
            assign(8, (before.b - frame(e.x + 10)) * 1000. / s.rate());
            break;
        case newRange:
            if (e.getDistanceFromDragStart() > 2)
                range(snap(anchor), snap(f));
            break;
        case moveRange:
        case slide: {
            int delta = jlimit(-before.a, n() - before.b,
                               snap(before.a + (mode == slide ? point(e.x) : f) - anchor) - before.a);
            range(before.a + delta, before.b + delta);
            if (mode == slide && span < n())
                view(navLeft + delta, span);
            break;
        }
        case dragStem:
            if (e.getDistanceFromDragStart() > 3 && s.stemsReady()) {
                mode = idle;
                mouseHeld = false;
                StringArray paths;
                auto batch = s.stemFiles;
                for (int i = 0; i < 4; ++i) {
                    if (dragStemIndex >= 0 && dragStemIndex != i) continue;
                    auto& file = batch->files[i];
                    if (!file.path.existsAsFile()) {
                        s.stemFiles.reset();
                        s.status = "Rebuilding stem files. Drag again when ready.";
                        return;
                    }
                    paths.add(file.path.getFullPathName());
                }
                for (int i = 0; i < 4; ++i)
                    if (dragStemIndex < 0 || dragStemIndex == i) batch->files[i].keep = true;
                if (!DragAndDropContainer::performExternalDragDropOfFiles(paths, false, this))
                    s.status = "Could not start drag. Try again.";
            }
            break;
        case dragFile:
            if (e.getDistanceFromDragStart() > 3 && s.rendered) {
                mode = idle;
                s.rendered->keep = true;
                mouseHeld = false;
                DragAndDropContainer::performExternalDragDropOfFiles({s.rendered->path.getFullPathName()},
                                                                     false, this);
            }
            break;
        default:
            break;
        }
    }
    void mouseUp(const MouseEvent &e) override {
        if(warpDrag){warpDrag=false;mouseHeld=false;remember(before);return;}
        mouseHeld = false;
        if(n() && current().a!=before.a && (mode==edgeA||mode==newRange||mode==slide||mode==moveRange||(mode==adjust&&param==0))){
            SpinLock::ScopedLockType guard(s.gate);s.pos=s.src.edit.a;
        }
        if (n() && mode == seek) {
            SpinLock::ScopedLockType guard(s.gate);
            s.playing = scrubResume != 0;
            s.pos = jlimit(s.src.edit.a, s.src.edit.b - 1, frame(e.x));
        }
        if (n() && mode == newRange && e.getDistanceFromDragStart() <= 2)
            cue(anchor);
        else if (mode != idle && mode != seek && mode != pan && mode != scroll && mode != dragFile && mode != dragStem &&
                 e.getDistanceFromDragStart() > 1)
            remember(before);
        mode = idle;
    }
    enum Symbol { Repeat, Metro, Chevron, Speaker, Zoom, Fit, History, Folder };
    static void glyph(Graphics &g, Box r, int kind, Colour colour) {
        Graphics::ScopedSaveState guard(g);
        g.addTransform(AffineTransform::translation(float(r.getCentreX() - 12), float(r.getCentreY() - 12)));
        g.setColour(colour);
        Path p;
        auto stroke = [&](std::initializer_list<Point<float>> points) {
            auto i = points.begin();
            p.startNewSubPath(*i++);
            while (i != points.end())
                p.lineTo(*i++);
        };
        switch (kind) {
        case Repeat:
            stroke({{15, 2}, {18, 5}, {15, 8}});
            p.startNewSubPath(18, 5);
            p.lineTo(7, 5);
            p.quadraticTo(3, 5, 3, 9);
            p.lineTo(3, 12);
            stroke({{9, 16}, {6, 19}, {9, 22}});
            p.startNewSubPath(6, 19);
            p.lineTo(17, 19);
            p.quadraticTo(21, 19, 21, 15);
            p.lineTo(21, 12);
            break;
        case Metro:
            stroke({{4, 21}, {9, 3}, {14, 3}, {20, 21}, {4, 21}});
            stroke({{12, 18}, {20, 6}});
            stroke({{15, 10}, {18, 12}});
            stroke({{6, 17}, {18, 17}});
            break;
        case Chevron:
            stroke({{8, 10}, {12, 14}, {16, 10}});
            break;
        case Speaker:
            stroke({{3, 9}, {7, 9}, {12, 5}, {12, 19}, {7, 15}, {3, 15}, {3, 9}});
            p.startNewSubPath(16, 9);
            p.quadraticTo(19, 12, 16, 15);
            p.startNewSubPath(19, 6);
            p.quadraticTo(25, 12, 19, 18);
            break;
        case Zoom:
            p.addEllipse(3, 3, 14, 14);
            stroke({{15, 15}, {21, 21}});
            stroke({{7, 10}, {13, 10}});
            stroke({{10, 7}, {10, 13}});
            break;
        case Fit:
            stroke({{8, 4}, {4, 4}, {4, 8}});
            stroke({{16, 4}, {20, 4}, {20, 8}});
            stroke({{4, 16}, {4, 20}, {8, 20}});
            stroke({{20, 16}, {20, 20}, {16, 20}});
            break;
        case History:
            p.addCentredArc(12, 12, 9, 9, 0, -1.15f, 4.0f, true);
            stroke({{3, 3}, {3.8f, 8.5f}, {9, 8}});
            stroke({{12, 7}, {12, 12}, {15, 14}});
            break;
        case Folder:
            stroke({{3, 19}, {3, 5}, {10, 5}, {12, 8}, {21, 8}, {21, 19}, {3, 19}});
            break;
        }
        g.strokePath(p, PathStrokeType(1.7f, PathStrokeType::curved, PathStrokeType::rounded));
    }

    void paint(Graphics &g) override {
        sync();
        controls.clear();
        ColourGradient backdrop(Colour(0xff28292c), 80.f, -80.f, Colour(0xff09090b), 690.f, 690.f, false);
        backdrop.addColour(.53, Colour(0xff141416));
        g.setGradientFill(backdrop);
        g.fillAll();
        auto glass = [&](Box box, float radius, bool bright = false, bool hot = false) {
            Graphics::ScopedSaveState save(g);
            auto r = box.toFloat().reduced(.6f);
            float x = r.getX(), y = r.getY(), bottom = r.getBottom();
            g.setColour(Colours::black.withAlpha(.22f));
            g.fillRoundedRectangle(r.translated(0.f, 1.5f), radius);
            ColourGradient fill(white.withAlpha(bright ? .99f : hot ? .22f : .125f), x, y,
                                white.withAlpha(bright ? .79f : hot ? .12f : .06f), x, bottom, false);
            fill.addColour(.65, white.withAlpha(bright ? .86f : hot ? .105f : .046f));
            g.setGradientFill(fill);
            g.fillRoundedRectangle(r, radius);
            ColourGradient rim(white.withAlpha(bright ? .95f : .37f), x, y,
                               white.withAlpha(.17f), x, bottom, false);
            rim.addColour(.45, white.withAlpha(.075f));
            g.setGradientFill(rim);
            g.drawRoundedRectangle(r, radius, 1.f);
        };
        const auto edit = current();
        bool loaded = n() > 0;
        bool playing, loop;
        double pos;
        {
            SpinLock::ScopedLockType guard(s.gate);
            playing = s.playing;
            loop = s.loop;
            pos = s.pos;
        }
        Point<int> mouse = getMouseXYRelative();
        auto label = [&](String text, Box bounds, float height, Colour c = white,
                         int align = Justification::centredLeft, bool bold = false, bool mono = false) {
            g.setFont(face(height, bold, mono));
            g.setColour(c);
            g.drawText(text, bounds, align, true);
        };
        auto round = [&](Box bounds, Colour c, float radius = 6) {
            g.setColour(c);
            g.fillRoundedRectangle(bounds.toFloat(), radius);
        };
        auto rule = [&](int y) {
            g.setColour(line);
            g.drawHorizontalLine(y, 26, 874);
        };
        auto button = [&](Box r, String text, std::function<void()> fn, bool active = false,
                          bool enabled = true, String tip = String()) {
            bool over = r.contains(mouse) && enabled;
            if (enabled) glass(r, jmin(15.f, r.getHeight() * .36f), active, over);
            else round(r, white.withAlpha(.04f), 12);
            label(text, r, 16, enabled ? (active ? ink : white) : dim.darker(.25f), Justification::centred,
                  active);
            if (enabled)
                controls.push_back({r, tip, fn});
        };
        auto field = [&](Box r, String name, int id, String text, bool enabled = true) {
            bool hot = enabled && r.contains(mouse);
            if (hot)
                round(r, tile);
            label(name, r.withTrimmedLeft(10).withHeight(21), 14, dim);
            label(text, r.withTrimmedLeft(10).withTrimmedTop(19), 18, enabled ? white : dim,
                  Justification::centredLeft, false, true);
            if (enabled)
                controls.push_back(
                    {r, "Drag up/down. Left for coarse, right for fine. Double-click to type.", {}, id});
        };
        for (int i = 0; i < 6; ++i) {
            int h[] = {9, 20, 30, 17, 25, 11};
            round({26 + i * 5, 28 - h[i] / 2, 3, h[i]}, white, 1.5f);
        }
        label("WaveConvert", {67, 9, 230, 38}, 24, white, Justification::centredLeft, true);
        auto plain = [&](Box r, String text, std::function<void()> fn, bool on = false,
                         String tip = String()) {
            bool hot = r.contains(mouse);
            if (hot)
                round(r, tile);
            label(text, r, 16, on || hot ? white : dim, Justification::centred, on);
            controls.push_back({r, tip, fn});
        };
        auto divider = [&](int x, int y, int h) {
            g.setColour(line);
            g.drawVerticalLine(x, y, y + h);
        };
        auto icon = [&](Box r, int kind, String tip, std::function<void()> action, bool on = false) {
            bool hot = r.contains(mouse);
            if (on || hot)
                glass(r, 13, on, hot);
            glyph(g, r, kind, on ? ink : hot ? white : dim);
            controls.push_back({r, tip, action});
        };
        glass({320, 7, 262, 44}, 22);
        glass({324 + roundToInt(tab * 128), 11, 126, 36}, 18, false, true);
        for (int i = 0; i < 2; ++i) {
            Box bounds{323 + i * 128, 9, 128, 40};
            bool selected = int(s.split) == i;
            label(i ? "Separation" : "Export", bounds, 17, selected || bounds.contains(mouse) ? white : dim,
                  Justification::centred, selected);
            controls.push_back({bounds, {}, [this, i] { kit=false; s.split = i != 0; }});
        }
        if (!s.loading && !s.separating) {
            icon({730, 10, 38, 38}, History, "Recent imports", [this] { recent(); });
            if (loaded)
                button({780, 12, 94, 34}, importing ? "Close" : "+ Import", [this] {
                    importing = !importing;
                    link.setVisible(importing);
                    if (importing) {
                        link.grabKeyboardFocus();
                        link.selectAll();
                    }
                });
        }
        const double now=Time::getMillisecondCounterHiRes();
        if(s.loading){
            if(!wasLoading)loadingStart=now;
            wasLoading=true;
            round(wave,Colour(0xff151515),5);
            double t=(now-loadingStart)*.001;
            float amount=float(1-std::exp(-t*7));
            for(int i=0;i<848;i++){
                double x=i/847.;
                float ripple=float(.5+.5*std::sin(4.0*t-8*x));
                float motion=float(std::sin(MathConstants<double>::pi*x)*(.16+.84*ripple));
                float old=loaded?peaks[i]*66:0;
                float bar=1+motion*(6+18*std::abs(std::sin(i*.33+t)*std::cos(i*.082-t)));
                float height=old*(1-amount)+amount*bar;
                g.setColour(white.withAlpha((1-amount)*.70f+amount*(.16f+.28f*ripple)));
                g.drawVerticalLine(26+i,237-height,237+height);
            }
            return;
        }
        if(wasLoading){revealStart=now;wasLoading=false;}
        float reveal=jlimit(0.f,1.f,float((now-revealStart)/320.));
        reveal=reveal*reveal*(3-2*reveal);
        if (!loaded || (importing && !s.separating)) {
            g.setColour(Colour(0xff555555));
            g.drawRoundedRectangle(26, 80, 534, 41, 6, 1);
            button({573, 80, 130, 41}, "Import URL", [this] { importURL(); }, true, !s.separating);
            button({715, 80, 159, 41}, "Open audio file", [this] { choose(false); }, false, !s.separating);
        } else {
            label(s.src.t->title + (edit.mix ? edit.suffix() : String()), {26, 73, 581, 52}, 23, white,
                  Justification::centredLeft, true);
            const auto info = s.src.t->estimate.replace("Est.  ", "");
            const auto bpm = info.upToFirstOccurrenceOf(" BPM", false, false).trim();
            const auto key = info.fromLastOccurrenceOf("/", false, false).trim();
            const bool hasTempo = bpm.getIntValue() > 0;
            const bool hasKey = key.isNotEmpty() && key != "--";
            if (hasTempo || hasKey) {
                int x = hasTempo && hasKey ? 666 : 770;
                glass({x, 80, 874 - x, 38}, 19);
                if (hasTempo) {
                    glyph(g, {x+9, 87, 24, 24}, Metro, dim);
                    label(bpm + " BPM", {x+35, 80, 67, 38}, 16, white, Justification::centred, true);
                }
                if (hasTempo && hasKey) divider(770, 90, 18);
                if (hasKey) {
                    label("Key", {782, 80, 28, 38}, 15, dim);
                    label(key, {812, 80, 55, 38}, 16, white, Justification::centred, true);
                }
            }
        }
        glass(wave, 12);
        glass(nav, 10);
        if(loaded&&reveal<1.f){
            for(int i=0;i<848;++i){
                float h=1+float(std::sin(i*MathConstants<double>::pi/847.))*(6+9*std::abs(std::sin(i*.33f)));
                g.setColour(white.withAlpha(.22f*(1.f-reveal)));
                g.drawVerticalLine(26+i,237-h,237+h);
            }
            g.beginTransparencyLayer(reveal);
        }
        if (loaded) {
            g.setColour(line);
            g.drawHorizontalLine(237, 26, 874);
            for (int i = 0; i <= 4; ++i) {
                int x = 26 + roundToInt(i * 848. / 4);
                label(clockText(frame(x) / s.rate()), {jlimit(26, 794, x - 40), 140, 80, 23}, 14, dim,
                      i == 0   ? Justification::centredLeft
                      : i == 4 ? Justification::centredRight
                               : Justification::centred,
                      false, true);
                g.setColour(line);
                g.drawVerticalLine(x, 162, 168);
            }
            if (grid) {
                const int origin = s.beatOrigin.load();
                double step = beat() * (grid == 2 ? 4 : 1);
                while (step / span * 848 < 6)
                    step *= 2;
                for (double f = origin + std::ceil((left - origin) / step) * step; f < left + span;
                     f += step) {
                    g.setColour(Colour(0xff484848));
                    g.drawVerticalLine(pixel(roundToInt(f)), 168, 307);
                }
            }
            int start = pixel(edit.a), end = pixel(edit.b);
            g.setColour(white.withAlpha(.038f));
            g.fillRect(Box(start, 168, end - start, 139).getIntersection(wave));
            if (shown != s.rendered.get())
                refreshRender();
            for (int i = 0; i < 848; ++i) {
                bool selected = i + 26 >= start && i + 26 < end;
                bool useRender = shown && selected &&
                                 (edit.mix || edit.reverse || edit.processing() || edit.in ||
                                  edit.out || edit.cross);
                float h = jlimit(.55f, 65.f, (useRender ? renderPeaks[i] : peaks[i]) * 66);
                g.setColour(i + 26 >= start && i + 26 < end ? Colour(0xffd0d0d0) : Colour(0xff565656));
                g.drawVerticalLine(26 + i, 237 - h, 237 + h);
                g.setColour(Colour(0xff727272));
                g.drawVerticalLine(26 + i, 334 - 15 * overview[i], 335 + 15 * overview[i]);
            }
            for (int side : {0, 1}) {
                int x = side ? end : start;
                int fade = side ? pixel(edit.b - edit.out) - 10 : pixel(edit.a + edit.in) + 10;
                if (x >= 26 && x <= 874) {
                    round({x - 1, 168, 2, 139}, white, 1);
                    round({x - 4, 225, 8, 24}, white, 3);
                    g.setColour(ink);
                    g.drawVerticalLine(x, 230, 244);
                }
                Graphics::ScopedSaveState guard(g);
                g.reduceClipRegion(wave);
                if (side ? edit.out : edit.in) {
                    g.setColour(ink);
                    g.drawLine(float(x), 302, float(fade), 175, 3);
                    g.setColour(white);
                    g.drawLine(float(x), 302, float(fade), 175, 1.5f);
                }
                round({fade - 4, 171, 8, 8}, white, 3);
            }
            int x = pixel(roundToInt(pos));
            if (x >= 26 && x <= 874) {
                g.setColour(ink);
                g.fillRect(x - 2, 168, 4, 139);
                g.setColour(white);
                g.fillRect(x, 164, 1, 143);
                Path marker;
                marker.addTriangle(float(x - 5), 160, float(x + 5), 160, float(x), 168);
                g.fillPath(marker);
            }
            auto stripe = [&](int a, int b, int y, int h) {
                int w = jmax(5, roundToInt(848. * (b - a) / n()));
                Box r(jmin(874 - w, 26 + roundToInt(848. * a / n())), y, w, h);
                round(r, white.withAlpha(.16f), 4);
                g.setColour(dim);
                g.drawRoundedRectangle(r.toFloat(), 4, 1);
            };
            if (edit.length() < n())
                stripe(edit.a, edit.b, 317, 15);
            if (span < n())
                stripe(left, left + span, 335, 16);
        } else {
            for (int i = 0; i < 100; i++) {
                int h = 2 + int(20 * std::pow(std::sin(i * .125), 2) * std::pow(std::sin(i * .69), 2));
                round({251 + 4 * i, 237 - h, 2, h * 2}, Colour(0xff404040), 1);
            }
        }
        if(loaded&&reveal<1.f)g.endTransparencyLayer();
        if (!loaded) {
            if (s.status.isNotEmpty())
                label(s.status, {26, 368, 848, 60}, 16, dim, Justification::centred);
            return;
        }
        glass({14, 363, 872, 60}, 28);
        Box playBox(26, 372, 42, 42);
        g.setColour(playBox.contains(mouse) ? dim : white);
        g.fillEllipse(playBox.toFloat());
        controls.push_back({playBox, "Play / stop   Space", [this] { transport(); }});
        g.setColour(ink);
        if (playing)
            g.fillRoundedRectangle(40, 386, 14, 14, 2);
        else {
            Path p;
            p.addTriangle(42, 384, 42, 402, 56, 393);
            g.fillPath(p);
        }
        Box position(80, 371, 126, 44);
        label(clockText(pos / s.rate()), position, 21, white, Justification::centred, false, true);
        controls.push_back({position, "Drag to seek or double-click to type", {}, 9});
        icon(
            {215, 374, 38, 38}, Repeat, "Loop selection",
            [this] {
                SpinLock::ScopedLockType guard(s.gate);
                s.loop = !s.loop;
            },
            loop);
        icon(
            {265, 374, 38, 38}, Metro, "Metronome   M", [this] { s.clickOn = !s.clickOn.load(); },
            s.clickOn.load());
        icon({304, 377, 25, 32}, Chevron, "Choose click or drums, level and downbeat", [this] { clickMenu(); });
        Box tempoControl(334, 373, 117, 40);
        if (tempoControl.contains(mouse))
            round(tempoControl, tile);
        label(String(tempo(), 2) + " BPM", tempoControl, 16, s.clickOn ? white : dim, Justification::centred,
              false, true);
        controls.push_back(
            {tempoControl, "Drag or scroll: left 1 BPM, middle 0.1, right 0.01. Double-click to type.", {}, 4});
        divider(465, 380, 26);
        Box volume(479, 375, 94, 36);
        if (volume.contains(mouse))
            round(volume, tile);
        glyph(g, {480, 375, 36, 36}, Speaker, white);
        label(String(roundToInt(value(3))) + "%", volume.withTrimmedLeft(35), 16, dim,
              Justification::centred);
        controls.push_back({volume, "Preview volume: drag up or down", {}, 3});
        icon({786, 374, 38, 38}, Zoom, "Zoom to selection", [this] {
            auto e = current();
            int pad = jmax(32, e.length() / 16);
            view(e.a - pad, e.length() + 2 * pad);
        });
        icon({836, 374, 38, 38}, Fit, "Fit entire track", [this] { view(0, n()); });
        if(s.rhythm.drums)
            button({600,376,126,34},"Drums",[this]{kit=!kit;},kit);
        if(kit){
            auto &r=s.rhythm;
            for(int i=0;i<4;i++)
                plain({26+102*i,442,97,32},StringArray{"Straight","Break","Half time","Clear"}[i],[this,i]{
                    const int presets[][3]={{0x1111,0x1010,0x5555},{0x441,0x1010,0x5755},{0x401,0x100,0x5555},{0,0,0}};
                    SpinLock::ScopedLockType lock(s.gate);
                    for(int j=0;j<3;j++)s.rhythm.mask[j]=presets[i][j];
                });
            label("Drums  "+String(roundToInt(r.level*100))+"%",{470,441,119,34},16);
            for(int i=0;i<2;++i)
                button({590+i*43,441,37,33},i?"+":"-",[this,i]{
                    SpinLock::ScopedLockType lock(s.gate);
                    s.rhythm.level=jlimit(0.f,1.f,s.rhythm.level+(i?.05f:-.05f));
                });
            button({774,441,100,33},"Done",[this]{kit=false;});
            for(int j=0;j<3;j++){
                int y=488+j*44;
                button({26,y,114,34},StringArray{"Kick +","Snare +","Hat +"}[j],[this,j]{loadHit(j);},false,true,"Load your own hit");
                for(int i=0;i<16;i++){
                    Box cell(161+i*43+8*(i/4),y,37,34);
                    bool on=r.mask[j]&(1<<i);
                    round(cell,on?white:(cell.contains(mouse)?Colour(0xff505050):i%4?tile:line),5);
                    controls.push_back({cell,"Step "+String(i+1),[this,i,j]{
                        SpinLock::ScopedLockType lock(s.gate);
                        s.rhythm.mask[j]^=1<<i;
                    }});
                }
            }
        }else if (!s.split) {
            for (int i = 0; i < 3; i++) {
                Box r{26 + i * 115, 443, 110, 32};
                plain(
                    r, StringArray{"Selection", "Beat grid", "Sound"}[i], [this, i] { tool = i; }, tool == i);
                if (tool == i)
                    round({r.getX() + 16, 477, 78, 2}, white, 1);
            }
            if (tool != 2 &&
                (edit.processing() || edit.in || edit.out || edit.reverse || edit.cross)) {
                g.setColour(white);
                g.fillEllipse(349, 457, 5, 5);
            }
            if (tool != 1 && grid) {
                g.setColour(white);
                g.fillEllipse(234, 457, 5, 5);
            }
            if (tool == 0) {
                for (int i = 0; i < 3; i++) {
                    field({26 + i * 196, 491, 177, 49}, StringArray{"Start", "End", "Length"}[i], i,
                          clockText(value(i)));
                    if (i < 2)
                        divider(211 + i * 196, 498, 36);
                }
                button({604,496,126,38},"Auto trim",[this]{autoTrim();},false,true,"Restore detected start and end");
                button(
                    {742, 496, 132, 38}, "Select all", [this] { range(0, n(), true); }, false, true,
                    "Reset selection   Esc");
            } else if (tool == 1) {
                field({26, 491, 102, 49}, s.followHost ? "Host BPM" : "Grid BPM", 4, String(tempo(), 2));
                button(
                    {150, 496, 154, 38}, StringArray{"Grid off", "Beat snap", "Bar snap"}[grid] + "   ...",
                    [this] { gridMenu(); }, false, true, "Set BPM, snap or downbeat");
                divider(331, 499, 32);
                label("Select", {365, 495, 87, 40}, 16, dim);
                for (int i = 0; i < 4; i++) {
                    int bars = 1 << i;
                    button({450 + 108 * i, 496, 100, 38}, String(bars) + (i ? " bars" : " bar"),
                           [this, bars] {
                               int a = current().a, b = a + roundToInt(beat() * 4 * bars);
                               range(a, jmin(n(), b), true);
                               if (b > n())
                                   s.status = "Selection trimmed at end of track";
                           });
                }
            } else {
                for(int i=0;i<4;++i)
                    plain({395+i*84,442,81,33},StringArray{"Music","Drums","Tape","Warp"}[i],[this,i]{
                        auto e=current();e.stretch=i;change(e);
                    },edit.stretch==i,StringArray{"Preserve pitch","Short windows for percussion","Speed also changes pitch","Move the middle of the clip earlier or later"}[i]);
                if(edit.stretch==3){
                    Box bar(737,443,137,32);
                    round(bar,tile);
                    round({740+(edit.warp-25)*125/50,448,4,22},white,2);
                    controls.push_back({bar,"Drag midpoint between 25% and 75%",[this]{warpDrag=true;}});
                }
                field({26, 493, 100, 43}, "Pitch", 5, String(edit.pitch) + " st", loaded);
                field({134, 493, 102, 43}, "Tempo", 6, String(edit.speed * 100, 2) + "%", loaded);
                field({244, 493, 118, 43}, "Fade in", 7, String(value(7), 1) + " ms", loaded);
                field({370, 493, 118, 43}, "Fade out", 8, String(value(8), 1) + " ms", loaded);
                button(
                    {498, 493, 95, 43}, "Reverse",
                    [this] {
                        auto e = current();
                        e.reverse = !e.reverse;
                        change(e);
                    },
                    edit.reverse, loaded);
                button(
                    {601, 493, 121, 43}, "Zero snap", [this] { zero = !zero; }, zero, loaded,
                    "Find a nearby zero crossing when trimming");
                button(
                    {730, 493, 144, 43}, "Loop blend",
                    [this] {
                        auto e = current();
                        e.cross = !e.cross;
                        change(e);
                    },
                    edit.cross, loaded, "Smooth the loop boundary over 5 ms");
            }
            rule(554);
            icon({26, 571, 42, 42}, Folder, "Choose export folder", [this] {
                if (!s.exporting)
                    choose(true);
            });
            label(s.folder.getFullPathName(), {82, 568, 404, 26}, 16);
            label("24-bit WAV" +
                      (loaded ? String("    /    ") + String(s.rate() / 1000., 1) + " kHz" : String()),
                  {82, 593, 404, 20}, 14, dim);
            button(
                {503, 570, 167, 42}, s.exporting ? "Saving..." : "Export WAV", [this] { s.save(); }, false,
                s.rendered && !s.exporting);
            button(
                {680, 570, 194, 42},
                s.rendered      ? "Drag to DAW"
                : s.changed < 0 ? "Render failed"
                : loaded        ? "Preparing..."
                                : "Drag to DAW",
                [this] { mode = dragFile; }, true, bool(s.rendered), "Drag into the Playlist");
        } else {
            bool available = s.src.layers && edit.a >= s.src.layers->first && edit.b <= s.src.layers->last;
            if (s.separating) {
                glass({14, 448, 872, 169}, 22);
                label("Separating stems", {36, 466, 520, 36}, 23, white, Justification::centredLeft, true);
                label(StringArray{"Fast", "High", "Ultra"}[s.quality] + " quality",
                      {36, 504, 104, 30}, 17, dim);
                g.setColour(dim);
                g.fillEllipse(143.f, 517.f, 4.f, 4.f);
                label(s.region ? "Selection" : "Full track", {158, 504, 190, 30}, 17, dim);
                button(
                    {751, 478, 113, 40}, s.cancel ? "Cancelling" : "Cancel", [this] { s.cancel = true; },
                    false, !s.cancel);
            } else if (!available || settings) {
                label("Audio range", {26, 457, 320, 27}, 16, dim);
                label("Quality", {356, 457, 300, 27}, 16, dim);
                for (int i = 0; i < 2; i++)
                    button(
                        {26 + i * 136, 493, 126, 40}, i ? "Selection" : "Full track",
                        [this, i] { s.region = i == 1; }, int(s.region) == i);
                divider(323, 463, 69);
                for (int i = 0; i < 3; i++)
                    button(
                        {356 + i * 101, 493, 92, 40}, StringArray{"Fast", "High", "Ultra"}[i],
                        [this, i] { s.quality = i; }, s.quality == i);
                if (available)
                    plain({26, 563, 143, 41}, "Back to mixer", [this] { settings = false; });
                else if (s.src.layers)
                    label("Selection outside the separated range", {26, 561, 550, 44}, 16, dim);
                button({666, 561, 208, 46}, "Separate stems", [this] { s.separate(); }, true, !s.loading);
            } else {
                const bool ready = s.stemsReady();
                const bool failed = s.stemFiles && s.stemFiles->matches(s.src) && !s.stemFiles->ready;
                if (failed)
                    button({659, 442, 214, 36}, "Retry", [this] { s.stemFiles.reset(); });
                else
                    button({659, 442, 214, 36}, ready ? "Drag all stems" : "Preparing WAVs…",
                           [this] { dragStemIndex = -1; mode = dragStem; }, true, ready,
                           "Drag four separate WAVs of the selection at original levels");
                for (int i = 0; i < 2; i++)
                    button(
                        {659 + i * 110, 485, 104, 34}, i ? "Stems" : "Original",
                        [this, i] {
                            auto e = current();
                            e.mix = i == 1;
                            change(e);
                        },
                        int(edit.mix) == i);
                plain({659, 526, 214, 36}, "Separation settings", [this] { settings = true; });
                button({659, 573, 215, 39}, "Go to export", [this] { s.split = false; });
                divider(628, 453, 154);
                for (int i = 0; i < 4; ++i) {
                    int x = 26, y = 440 + 45 * i;
                    label(names[i], {x, y, 98, 43}, 17, white);
                    auto toggle = [this, i](bool solo) {
                        auto e = current();
                        e.mix = true;
                        auto &state = solo ? e.solo[i] : e.mute[i];
                        state = !state;
                        if (state)
                            (solo ? e.mute[i] : e.solo[i]) = false;
                        change(e);
                    };
                    button(
                        {x + 100, y + 6, 34, 31}, "M", [toggle] { toggle(false); }, edit.mute[i], true,
                        "Mute");
                    button(
                        {x + 142, y + 6, 34, 31}, "S", [toggle] { toggle(true); }, edit.solo[i], true,
                        "Solo");
                    round({235, y + 20, 198, 3}, line);
                    int filled = roundToInt((edit.db[i] + 60) * 198. / 66);
                    round({235, y + 20, filled, 3}, white);
                    round({230 + filled, y + 15, 10, 13}, white, 4);
                    label(String(edit.db[i], 2) + " dB", {441, y, 87, 43}, 16, white,
                          Justification::centredRight, false, true);
                    controls.push_back(
                        {{224, y + 1, 306, 41}, "Drag level or double-click to type", {}, 10 + i});
                    button({541, y + 6, 69, 31}, "Drag",
                           [this, i] { dragStemIndex = i; mode = dragStem; }, false, ready,
                           "Drag " + names[i] + " WAV at original level");
                    g.setColour(ready ? white : dim);
                    for (int dx : {550, 554})
                        for (int dy : {17, 21, 25})
                            g.fillEllipse(float(dx), float(y + dy), 2.f, 2.f);
                }
            }
        }
        if ((s.separating && !s.split) || (!s.separating && s.status.isNotEmpty()))
            rule(629);
        if (s.separating) {
            const int progressY = s.split && !kit ? 552 : 634;
            bool measured = s.stage.containsChar('|');
            int pct = s.stage.getIntValue();
            int elapsed = int((Time::getMillisecondCounterHiRes() - s.started) / 1000);
            label(s.cancel   ? "Cancelling..."
                  : measured ? s.stage.fromFirstOccurrenceOf("|", false, false)
                                   .upToFirstOccurrenceOf("   /   Chunk", false, false)
                             : s.stage,
                  {36, progressY, 558, 27}, 16, white);
            String timing = (measured ? String(pct) + "%   " : "") +
                            clockText(elapsed).upToFirstOccurrenceOf(".", false, false);
            if (measured && pct >= 3 && pct < 100 && s.computeStart > 0) {
                double eta =
                    (Time::getMillisecondCounterHiRes() - s.computeStart) / 1000. * (100 - pct) / pct;
                timing +=
                    "   ~" + clockText(jmin(eta, 86400.)).upToFirstOccurrenceOf(".", false, false) + " left";
            }
            label(timing, {600, progressY, 264, 27}, 16, white, Justification::centredRight, false, true);
            round({36, progressY + 33, 828, 5}, white.withAlpha(.13f), 2.5f);
            if (measured)
                round({36, progressY + 33, roundToInt(jlimit(0,100,pct) * 8.28), 5}, white, 2.5f);
            else
                round({36 + roundToInt(350. * (1. - std::cos(Time::getMillisecondCounterHiRes() * .003))), progressY + 33, 128, 5},
                      white, 2);
        } else {
            label(s.status, {26, 637, 848, 36}, 16, dim);
        }
    }
};
struct Editor final : AudioProcessorEditor {
    Workspace ui;
    Editor(Sampler &s) : AudioProcessorEditor(s), ui(s) {
        addAndMakeVisible(ui);
        setWantsKeyboardFocus(true);
        setResizable(true, true);
        setResizeLimits(720, 552, 1620, 1242);
        if (auto *c = getConstrainer())
            c->setFixedAspectRatio(900. / 690.);
        setSize(900, 690);
    }
    void resized() override {
        ui.setTransform(AffineTransform::scale(jmin(getWidth() / 900.f, getHeight() / 690.f)));
    }
    bool keyPressed(const KeyPress &key) override { return ui.keyPressed(key); }
    bool keyStateChanged(bool down) override { return ui.keyStateChanged(down); }
};
AudioProcessorEditor *Sampler::createEditor() { return new Editor(*this); }
AudioProcessor *JUCE_CALLTYPE createPluginFilter() { return new Sampler(); }
