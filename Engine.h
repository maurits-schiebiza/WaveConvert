#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_cryptography/juce_cryptography.h>
#include <atomic>
#include <numeric>
using namespace juce;
using Buf = AudioBuffer<float>;
#include "Analysis.h"
#include "Rhythm.h"
#include "dsp/signalsmith-stretch.h"
static String executable(String name){
#if JUCE_WINDOWS
    return name+".exe";
#else
    return name;
#endif
}

static File storage() {
    return File::getSpecialLocation(File::userApplicationDataDirectory).getChildFile("WaveConvert");
}
static String clockText(double seconds) {
    auto ms = roundToInt(jmax(0., seconds) * 1000);
    return String::formatted("%02d:%02d.%03d", ms / 60000, ms / 1000 % 60, ms % 1000);
}
struct Track {
    Buf audio;
    String title, estimate, id;
    int firstSound=0,afterSound=0;
    void detectEdges(){
        // Leave the source untouched. Never remove quiet intervals inside the song.
        const int length=size();
        firstSound=0;afterSound=length;
        const int window=jmax(1,roundToInt(rate*.005));
        const int minimumGap=roundToInt(rate*.08);
        if(length<=minimumGap)return;
        const float peak=audio.getMagnitude(0,length);
        if(peak<.00001f)return;
        const float threshold=jmin(.001f,peak*.0032f);
        int first=-1,last=-1;
        for(int i=0;i<length;i+=window){
            const int frames=jmin(length-i,window);
            bool active=false;
            for(int ch=0;ch<audio.getNumChannels();++ch){
                if(audio.getRMSLevel(ch,i,frames)>=threshold ||
                   audio.getMagnitude(ch,i,frames)>=threshold*6){
                    active=true;break;
                }
            }
            if(active){
                if(first<0)first=i;
                last=i+frames;
            }
        }
        if(first<0)return;
        // Refine to a sample inside the boundary windows to keep the attack close to beat one.
        auto audible=[&](int i){
            for(int ch=0;ch<audio.getNumChannels();++ch)
                if(std::abs(audio.getSample(ch,i))>=threshold*.5f)return true;
            return false;
        };
        while(first<last&&!audible(first))++first;
        while(last>first&&!audible(last-1))--last;
        if(first>=last)return;
        if(first>=minimumGap)firstSound=jmax(0,first-roundToInt(rate*.001));
        if(length-last>=minimumGap)afterSound=jmin(length,last+roundToInt(rate*.025));
    }
    double rate = 44100;
    int size() const { return audio.getNumSamples(); }
};
struct Layers {
    Buf audio[4];
    int first = 0, last = 0;
};
static const StringArray names{"Vocals", "Drums", "Bass", "Other"};
struct Edit {
    int a = 0, b = 0, in = 0, out = 0, pitch = 0;
    double speed = 1;
    int stretch=0, warp=50;
    bool processing() const {return pitch || speed!=1 || (stretch==3 && warp!=50);}
    bool reverse = false, mix = false, cross = false;
    float db[4]{};
    bool mute[4]{}, solo[4]{};
    int length() const { return b - a; }
    float gain(int i) const {
        bool any = solo[0] || solo[1] || solo[2] || solo[3];
        return mute[i] || (any && !solo[i]) ? 0.f : Decibels::decibelsToGain(db[i]);
    }
    String suffix() const {
        if (!mix)
            return {};
        int active = -1;
        for (int i = 0; i < 4; i++)
            if (gain(i) > 0) {
                if (active >= 0)
                    return " - Stems";
                active = i;
            }
        return active < 0 ? " - Muted" : " - " + names[active];
    }
};
struct Source {
    std::shared_ptr<Track> t;
    std::shared_ptr<Layers> layers;
    Edit edit;
    int channels() const { return edit.mix ? 2 : t->audio.getNumChannels(); }
    float raw(int ch, int frame, const float *gains) const {
        if (!edit.mix || !layers)
            return t->audio.getSample(jmin(ch, t->audio.getNumChannels() - 1), frame);
        if (frame < layers->first || frame >= layers->last)
            return 0;
        float v = 0;
        for (int i = 0; i < 4; ++i)
            if (gains[i])
                v += gains[i] * layers->audio[i].getSample(ch, frame - layers->first);
        return v;
    }
    float at(int ch, int index, const float *gains) const {
        auto &e = edit;
        auto get = [&](int i) { return raw(ch, e.reverse ? e.b - 1 - i : e.a + i, gains); };
        float sample = get(index);
        int tail = e.length() - 1 - index;
        if (e.in > 0 && index < e.in)
            sample *= float(index) / e.in;
        if (e.out > 0 && tail < e.out)
            sample *= float(tail) / e.out;
        if (e.cross) {
            int fade = jmin(e.length() / 4, int(t->rate * .005));
            if (fade > 0 && tail < fade) {
                float alpha = float(tail) / fade;
                sample = sample * alpha + get(tail) * (1 - alpha) * (e.in ? 0.f : 1.f);
            }
        }
        return sample;
    }
};
struct Render {
    File path;
    Buf processed;
    bool keep = false;
    // Peak index for the rendered selection, including live stem edits.
    std::vector<float> envelope;
    ~Render() {
        if (!keep && path != File()) {
            path.deleteFile();
            path.getParentDirectory().deleteFile();
        }
    }
};
static bool writeAudio(File file, const Buf &buffer, int offset, int size, double rate, int bits) {
    auto stream = file.createOutputStream();
    if (!stream)
        return false;
    WavAudioFormat format;
    std::unique_ptr<AudioFormatWriter> writer(
        format.createWriterFor(stream.get(), rate, (unsigned)buffer.getNumChannels(), bits, {}, 0));
    if (!writer)
        return false;
    stream.release();
    return writer->writeFromAudioSampleBuffer(buffer, offset, size) && writer->flush();
}
static bool readAudio(File file, Buf &buffer, double &rate, int maxFrames = 32000000) {
    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(fm.createReaderFor(file));
    if (!reader || reader->lengthInSamples < 1 || reader->lengthInSamples > maxFrames ||
        reader->numChannels < 1 || reader->numChannels > 2 || reader->sampleRate < 1000)
        return false;
    buffer.setSize((int)reader->numChannels, (int)reader->lengthInSamples);
    rate = reader->sampleRate;
    return reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
}
struct Sampler final : AudioProcessor, private AsyncUpdater {
    Sampler() : AudioProcessor(BusesProperties().withOutput("Out", AudioChannelSet::stereo(), true)) {}
    SpinLock gate;
    Source src;
    std::shared_ptr<Render> rendered;
    double pos = 0, device = 44100;
    bool playing = false, loop = true, split = false;
    Rhythm rhythm;
    float monitor = .8f;
    std::atomic<double> hostTempo{0}, manualTempo{120};
    std::atomic<bool> followHost{false}, clickOn{false}, accent{true};
    std::atomic<int> beatOrigin{0}, clickLevel{1};
    double gridTempo() const {
        auto host = hostTempo.load();
        return followHost && host > 0 && std::isfinite(host) ? host : manualTempo.load();
    }
    std::atomic<bool> closing{false}, cancel{false};
    bool loading = false, separating = false, building = false, exporting = false;
    String status, stage, lastExport;
    int quality = 2, revision = 0;
    bool region = false;
    double started = 0, changed = 0, computeStart = 0;
    CriticalSection queueLock;
    std::vector<std::function<void()>> queue;
    ThreadPool pool{3};
    ~Sampler() override {
        closing = true;
        pool.removeAllJobs(true, -1);
        cancelPendingUpdate();
    }
    void post(std::function<void()> f) {
        const ScopedLock l(queueLock);
        if (!closing) {
            queue.push_back(std::move(f));
            triggerAsyncUpdate();
        }
    }
    void handleAsyncUpdate() override {
        decltype(queue) list;
        {
            const ScopedLock l(queueLock);
            list.swap(queue);
        }
        for (auto &f : list)
            f();
    }
    int size() const { return src.t ? src.t->size() : 0; }
    double rate() const { return src.t ? src.t->rate : 44100.; }
    void prepareToPlay(double sr, int) override { device = sr; }
    void releaseResources() override {}
    void processBlock(Buf &output, MidiBuffer &midi) override {
        output.clear();
        midi.clear();
        if (auto *ph = getPlayHead())
            if (auto position = ph->getPosition())
                if (auto tempo = position->getBpm())
                    hostTempo.store(*tempo);
        SpinLock::ScopedTryLockType guard(gate);
        if (!guard.isLocked() || !playing || !src.t)
            return;
        auto &e = src.edit;
        auto *processed = rendered && rendered->processed.getNumSamples() ? &rendered->processed : nullptr;
        if ((e.processing()) && !processed)
            return;
        float gains[4];
        for (int j = 0; j < 4; ++j)
            gains[j] = e.gain(j);
        int length = processed ? processed->getNumSamples() : e.length();
        if (length <= 0)
            return;
        double scale = double(length) / e.length();
        // Source-frame phase follows seeks, loop wraps and time stretching.
        const bool ticking = clickOn.load(), emphasis = accent.load();
        const double interval = rate() * 60. / gridTempo(), originFrame = beatOrigin.load();
        const double secondsPerFrame = scale / rate();
        const float gain = .055f * float(1 << clickLevel.load());
        for (int i = 0; i < output.getNumSamples(); ++i) {
            if (pos >= e.b) {
                pos = e.a + std::fmod(pos - e.a, double(e.length()));
                if (!loop) {
                    playing = false;
                    pos = e.a;
                    break;
                }
            }
            double offset = jlimit(0., double(length - 1), (pos - e.a) * scale);
            int k = int(offset);
            float click = 0;
            if (ticking && rhythm.drums) click=rhythm.tick((pos-originFrame)/interval,interval*secondsPerFrame);
            else if (ticking) {
                double relative = pos - originFrame;
                double index = std::floor(relative / interval);
                double age = (relative - index * interval) * secondsPerFrame;
                if (age >= 0 && age < .035) {
                    bool down = emphasis && static_cast<int64_t>(index) % 4 == 0;
                    double envelope = std::min(1., age / .0008) * std::exp(-165. * age) * (1. - age / .035);
                    click = gain * (down ? 1.32f : 1.f) *
                            float(envelope *
                                  std::sin(MathConstants<double>::twoPi * (down ? 1680. : 1120.) * age));
                }
            }
            for (int c = 0; c < output.getNumChannels(); ++c) {
                auto sample = [&](int n) {
                    return processed ? processed->getSample(jmin(c, processed->getNumChannels() - 1), n)
                                     : src.at(c, n, gains);
                };
                float v = sample(k);
                output.setSample(
                    c, i, click + monitor * (v + (sample(jmin(k + 1, length - 1)) - v) * float(offset - k)));
            }
            pos += rate() / device / scale;
        }
    }
    void setEdit(Edit edit) {
        if (!src.t)
            return;
        edit.a = jlimit(0, size() - 1, edit.a);
        edit.b = jlimit(edit.a + 1, size(), edit.b);
        edit.in = jlimit(0, edit.length() / 2, edit.in);
        edit.out = jlimit(0, edit.length() / 2, edit.out);
        if (edit.mix && (!src.layers || edit.a < src.layers->first || edit.b > src.layers->last))
            edit.mix = false;
        std::shared_ptr<Render> old;
        {
            SpinLock::ScopedLockType guard(gate);
            old.swap(rendered);
            if(edit.a!=src.edit.a){
                beatOrigin=edit.a;
                pos=edit.a;
            }
            src.edit = edit;
            if (pos < edit.a || pos >= edit.b)
                pos = edit.a;
        }
        ++revision;
        changed = Time::getMillisecondCounterHiRes();
        lastExport.clear();
        status.clear();
    }
    bool run(StringArray args, File progressFile = {}) {
        ChildProcess p;
        if (!p.start(args, 0))
            return false;
        int tick = 0;
        while (p.isRunning()) {
            if (closing || (progressFile != File() ? cancel.load() : tick > 12000)) {
                p.kill();
                p.waitForProcessToFinish(2000);
                return false;
            }
            if (progressFile != File() && tick % 5 == 0) {
                auto info = progressFile.loadFileAsString().trim();
                if (info.isNotEmpty())
                    post([this, info] {
                        if (!computeStart && info.containsChar('|'))
                            computeStart = Time::getMillisecondCounterHiRes();
                        stage = info;
                    });
            }
            Thread::sleep(50);
            ++tick;
        }
        return p.getExitCode() == 0;
    }
    static File preference() {
        return File::getSpecialLocation(File::userApplicationDataDirectory)
            .getChildFile("WaveConvert")
            .getChildFile("output-folder.txt");
    }
    static File defaultFolder() {
        auto path = preference().loadFileAsString().trim();
        if (File::isAbsolutePath(path))
            return File(path);
        return File::getSpecialLocation(File::userMusicDirectory).getChildFile("WaveConvert");
    }
    File folder = defaultFolder();
    void chooseFolder(const File &selected) {
        auto settings = preference();
        if (settings.getParentDirectory().createDirectory().failed() ||
            !settings.replaceWithText(selected.getFullPathName())) {
            status = "Could not save your folder preference.";
            return;
        }
        folder = selected;
        status = "Output folder saved";
        lastExport.clear();
    }
    static String safeName(String name) {
        for (int i = 1; i < 32; ++i)
            name = name.replaceCharacter((juce_wchar)i, ' ');
        name = name.replaceCharacters("<>:\"/\\|?*", "_________")
                   .trim()
                   .substring(0, 160)
                   .trimCharactersAtEnd(" .");
        if (name.isEmpty())
            return "Sample";
        auto base = name.upToFirstOccurrenceOf(".", false, false).trim().toUpperCase();
        if (StringArray{"AUX", "PRN", "CON", "NUL", "CONIN$", "CONOUT$"}.contains(base) ||
            ((base.startsWith("COM") || base.startsWith("LPT")) && base.length() == 4 &&
             String("0123456789").containsChar(base[3])))
            name = "_" + name;
        return name;
    }
    struct StemFiles {
        std::weak_ptr<Layers> source;
        int a, b;
        Render files[4];
        bool ready = false;
        bool matches(const Source& input) const {
            return input.layers && source.lock() == input.layers &&
                   a == input.edit.a && b == input.edit.b;
        }
    };
    std::shared_ptr<StemFiles> stemFiles;
    bool preparingStems = false;
    bool stemsReady() const {
        return !loading && !separating && stemFiles && stemFiles->ready && stemFiles->matches(src);
    }
    void prepareStemFiles() {
        if (stemFiles && !stemFiles->matches(src))
            stemFiles.reset();
        if (!split || loading || separating || preparingStems || stemFiles || !src.layers ||
            src.edit.a < src.layers->first || src.edit.b > src.layers->last ||
            Time::getMillisecondCounterHiRes() - changed < 350)
            return;
        auto batch = std::make_shared<StemFiles>();
        batch->source = src.layers;
        batch->a = src.edit.a;
        batch->b = src.edit.b;
        preparingStems = true;
        pool.addJob([this, batch, layers = src.layers, track = src.t] {
            auto dir = storage().getChildFile("Drag").getChildFile(Uuid().toString());
            bool ok = dir.createDirectory().wasOk();
            for (int i = 0; ok && i < 4; ++i) {
                if (closing) return;
                auto& file = batch->files[i].path;
                file = dir.getChildFile(safeName(track->title).substring(0, 100) + " - " + names[i] + ".wav");
                ok = writeAudio(file, layers->audio[i], batch->a - layers->first,
                                batch->b - batch->a, track->rate, 24);
            }
            batch->ready = ok;
            post([this, batch] {
                preparingStems = false;
                if (!batch->matches(src)) return;
                stemFiles = batch;
                if (!batch->ready) status = "Cannot prepare stem WAVs. Check disk space and click Retry.";
            });
        });
    }
    void prepareDrag() {
        if (!src.t || building || rendered || loading || changed < 0 ||
            Time::getMillisecondCounterHiRes() - changed < 380)
            return;
        building = true;
        pool.addJob([this, input = src, rev = revision] {
            auto fail = [this, rev](String msg) {
                post([this, rev, msg] {
                    building = false;
                    if (rev == revision) {
                        changed = -1;
                        status = msg;
                    }
                });
            };
            auto result = std::make_shared<Render>();
            auto &e = input.edit;
            File dir = storage().getChildFile("Drag").getChildFile(Uuid().toString());
            if (dir.createDirectory().failed())
                return fail("Cannot create drag cache");
            result->path = dir.getChildFile(safeName(input.t->title).substring(0, 100) + e.suffix() + ".wav");
            Buf buffer(input.channels(), e.length());
            float gains[4];
            for (int j = 0; j < 4; ++j)
                gains[j] = e.gain(j);
            for (int c = 0; c < input.channels(); ++c) {
                auto *samples = buffer.getWritePointer(c);
                for (int n = 0; n < e.length(); ++n)
                    samples[n] = input.at(c, n, gains);
            }
            double sr = input.t->rate;
            if (e.processing()) {
                auto &out=result->processed;
                int count=e.length(), channels=buffer.getNumChannels();
                double speed=e.speed*(e.stretch==2?std::pow(2.,e.pitch/12.):1.);
                if(count/speed>66000000)return fail("Shorten the selection for this speed.");
                int target=jmax(1,roundToInt(count/speed));
                out.setSize(channels,target);
                if(e.stretch==2){
                    for(int c=0;c<channels;++c){
                        WindowedSincInterpolator sampler;
                        int skip=roundToInt(sampler.getBaseLatency()/speed);
                        std::vector<float> tmp(size_t(target+skip),0.f);
                        sampler.process(speed,buffer.getReadPointer(c),tmp.data(),target+skip,count,0);
                        out.copyFrom(c,0,tmp.data()+skip,target);
                    }
                }else{
                    signalsmith::stretch::SignalsmithStretch<float> fx;
                    if(e.stretch==1)fx.configure(channels,roundToInt(sr*.045),roundToInt(sr*.01));
                    else fx.presetDefault(channels,float(sr));
                    fx.setTransposeSemitones(float(e.pitch));
                    auto in=buffer.getArrayOfReadPointers();
                    auto dest=out.getArrayOfWritePointers();
                    if(e.stretch!=3 || e.warp==50){
                        if(!fx.exact(in,count,dest,target))return fail("Choose a longer clip or Tape mode.");
                    }else{
                        if(count<32 || target<32)return fail("Choose a longer clip for Warp.");
                        int mid=count/2, split=roundToInt(target*(e.warp/100.));
                        float left=float(mid)/split,right=float(count-mid)/(target-split);
                        int lead=fx.outputSeekLength(left), tail=fx.outputSeekLength(right);
                        if(mid<=lead || count-mid<=tail)return fail("Select a longer section for Warp.");
                        fx.outputSeek(in,lead);
                        const float* ip[2]{};
                        float* op[2]{};
                        auto part=[&](int a,int b,int x,int y){
                            for(int c=0;c<channels;++c){ip[c]=in[c]+a;op[c]=dest[c]+x;}
                            fx.process(ip,b-a,op,y-x);
                        };
                        int stop=target-int(tail/right);
                        part(lead,mid+tail,0,split);
                        part(mid+tail,count,split,stop);
                        for(int c=0;c<channels;++c)op[c]=dest[c]+stop;
                        fx.flush(op,target-stop,right);
                    }
                }
            }
            auto &finalAudio = result->processed.getNumSamples() ? result->processed : buffer;
            for (int start = 0; start < finalAudio.getNumSamples(); start += 64)
                result->envelope.push_back(
                    finalAudio.getMagnitude(start, jmin(64, finalAudio.getNumSamples() - start)));
            bool hot = finalAudio.getMagnitude(0, finalAudio.getNumSamples()) > 1.f;
            if (!writeAudio(result->path, finalAudio, 0, finalAudio.getNumSamples(), sr, 24))
                return fail("WAV preparation failed. Check disk space.");
            post([this, rev, result, hot] {
                building = false;
                if (revision != rev)
                    return;
                {
                    SpinLock::ScopedLockType guard(gate);
                    rendered = result;
                }
                if (hot)
                    status = "Peak exceeds 0 dBFS. Lower stem levels to avoid clipping.";
            });
        });
    }
    void save() {
        if (!rendered || exporting)
            return;
        exporting = true;
        pool.addJob([this, clip = rendered, to = folder, rev = revision] {
            auto dest = File();
            InterProcessLock lock("WaveConvertExport01");
            if (to.createDirectory().wasOk() && lock.enter(5000)) {
                auto base = clip->path.getFileNameWithoutExtension();
                dest = to.getChildFile(base + ".wav");
                for (int i = 2; dest.exists(); ++i)
                    dest = to.getChildFile(base + " (" + String(i) + ").wav");
                if (!clip->path.copyFileTo(dest))
                    dest = File();
                lock.exit();
            }
            post([this, dest, rev] {
                exporting = false;
                if (dest == File())
                    status = "Export failed. Check destination permissions.";
                else if (rev == revision) {
                    lastExport = dest.getFullPathName();
                    status = "Saved " + dest.getFileName();
                }
            });
        });
    }
    static File recentFile() { return storage().getChildFile("recent.json"); }
    static Array<var> recent() {
        auto data = JSON::parse(recentFile());
        if (auto *entries = data.getArray())
            return *entries;
        return {};
    }
    void remember(String location) {
        auto list = recent();
        for (int i = list.size(); --i >= 0;)
            if (list[i]["source"].toString() == location)
                list.remove(i);
        auto *item = new DynamicObject();
        item->setProperty("name", src.t->title);
        item->setProperty("source", location);
        item->setProperty("estimate", src.t->estimate);
        item->setProperty("id", src.t->id);
        list.insert(0, var(item));
        while (list.size() > 12)
            list.removeLast();
        storage().createDirectory();
        recentFile().replaceWithText(JSON::toString(var(list)));
    }
    void load(String url, File file) {
        if (loading || separating)
            return;
        loading = true;
        status.clear();
        {SpinLock::ScopedLockType guard(gate);playing=false;}
        pool.addJob([this, url, file] {
            auto fail = [this](String text) {
                post([this, text] {
                    loading = false;
                    status = text;
                });
            };
            auto tools = File::getSpecialLocation(File::userApplicationDataDirectory)
                             .getChildFile("WaveConvert/tools");
            TemporaryFile temp(".wav");
            File source = file;
            String name = file.getFileNameWithoutExtension();
            if (url.isNotEmpty()) {
                auto host = URL(url).getDomain().toLowerCase();
                if (!url.startsWithIgnoreCase("https://") ||
                    !StringArray{"youtube.com", "www.youtube.com", "m.youtube.com", "music.youtube.com",
                                 "youtu.be"}
                         .contains(host))
                    return fail("Use an HTTPS YouTube video link.");
                TemporaryFile raw(".media"), metadata(".txt");
                if (!run({tools.getChildFile(executable("yt-dlp")).getFullPathName(),
                          "--ignore-config", "--js-runtimes", "deno:"+tools.getChildFile(executable("deno")).getFullPathName(),
                          "--no-playlist",
                          "--playlist-end",
                          "1",
                          "--match-filter",
                          "!is_live",
                          "--no-part",
                          "--no-progress",
                          "--quiet",
                          "--fixup",
                          "never",
                          "--no-simulate",
                          "--print-to-file",
                          "after_move:%(track,title,id)s",
                          metadata.getFile().getFullPathName(),
                          "-f",
                          "bestaudio/best",
                          "-o",
                          raw.getFile().getFullPathName(),
                          "--",
                          url}))
                    return fail("Download failed. Check URL, access and installed tools.");
                if (!run({tools.getChildFile(executable("ffmpeg")).getFullPathName(), "-nostdin", "-loglevel",
                          "error", "-i", raw.getFile().getFullPathName(), "-vn", "-c:a", "pcm_s24le",
                          temp.getFile().getFullPathName()}))
                    return fail("Conversion failed. Install the YouTube tools.");
                source = temp.getFile();
                name = metadata.getFile().loadFileAsString().trim();
                if (name.isEmpty())
                    name = "Sample";
            }
            auto track = std::make_shared<Track>();
            if (!readAudio(source, track->audio, track->rate))
                return fail("Use a readable mono or stereo file up to 32 million frames.");
            track->detectEdges();
            track->title = name;
            track->id = SHA256(source).toHexString();
            track->estimate = estimateTrack(track->audio, track->rate, closing);
            post([this, track, url, file] {
                Source old;
                std::shared_ptr<Render> prev;
                {
                    SpinLock::ScopedLockType guard(gate);
                    old = std::move(src);
                    src = Source{};
                    src.t = track;
                    beatOrigin = track->firstSound;
                    double detected =
                        track->estimate.fromFirstOccurrenceOf("Est.", false, false).trim().getDoubleValue();
                    manualTempo = detected > 0 ? detected : 120.;
                    src.edit.a = track->firstSound;
                    src.edit.b = track->afterSound;
                    playing = false;
                    pos = src.edit.a;
                    prev.swap(rendered);
                }
                loading = false;
                setEdit(src.edit);
                remember(url.isNotEmpty() ? url : file.getFullPathName());
            });
        });
    }
    void separate() {
        if (separating || loading || !src.t)
            return;
        int first = region ? src.edit.a : 0, last = region ? src.edit.b : size();
        int padding = roundToInt(rate() * 3), begin = jmax(0, first - padding),
            end = jmin(size(), last + padding);
        auto dir = storage().getChildFile("stems");
        String key = src.t->id + "-" + String(begin) + "-" + String(end) + "-" + String(quality);
        File cache = storage().getChildFile("StemCache").getChildFile(key);
        computeStart = 0;
        started = Time::getMillisecondCounterHiRes();
        stage = "Preparing audio";
        status.clear();
        cancel = false;
        separating = true;
        pool.addJob([this, track = src.t, dir, cache, begin, end, q = quality] {
            auto fail = [this](String message) {
                post([this, message] {
                    separating = false;
                    status = cancel ? "Separation cancelled" : message;
                });
            };
            auto python = dir.getChildFile(SystemStats::getOperatingSystemType() & SystemStats::Windows ? "env/Scripts/python.exe":"env/bin/python3");
            bool cached = cache.getChildFile("complete").existsAsFile();
            File work = cached ? cache : cache.getSiblingFile("job-" + Uuid().toString());
            struct Cleanup {
                File path;
                ~Cleanup() {
                    if (path != File())
                        path.deleteRecursively();
                }
            } cleanup{cached ? File() : work};
            if (!cached) {
                if (!python.existsAsFile())
                    return fail("Install stem separation first.");
                if (work.createDirectory().failed() || !writeAudio(work.getChildFile("mix.wav"), track->audio,
                                                                   begin, end - begin, track->rate, 32))
                    return fail("Cannot write the mix. Check free disk space.");
                if (!run({python.getFullPathName(), dir.getChildFile("separate.py").getFullPathName(),
                          work.getFullPathName(), String(q)},
                         work.getChildFile("progress.txt"))) {
                    if (!cancel)
                        work.getChildFile("worker.log").copyFileTo(dir.getChildFile("last-error.log"));
                    return fail("Separation failed. See WaveConvert/stems/last-error.log.");
                }
                work.getChildFile("mix.wav").deleteFile();
            }
            auto layers = std::make_shared<Layers>();
            layers->first = begin;
            layers->last = end;
            for (int i = 0; i < 4; i++) {
                double sr;
                if (cancel || closing)
                    return fail("Cancelled");
                auto &part = layers->audio[i];
                if (!readAudio(work.getChildFile(names[i].toLowerCase() + ".wav"), part, sr) ||
                    part.getNumSamples() != end - begin || part.getNumChannels() != 2 || sr != track->rate)
                    return fail("Incomplete stems. Check the worker and stem cache.");
            }
            if (!cached && !cache.exists()) {
                work.getChildFile("complete").create();
                work.moveFileTo(cache);
            }
            post([this, layers] {
                separating = false;
                if (cancel) {
                    status = "Separation cancelled";
                    return;
                }
                auto previous = src.layers;
                {
                    SpinLock::ScopedLockType guard(gate);
                    src.layers = layers;
                }
                auto e = src.edit;
                e.mix = split && e.a >= layers->first && e.b <= layers->last;
                for (int i = 0; i < 4; ++i) {
                    e.solo[i] = e.mute[i] = false;
                    e.db[i] = 0;
                }
                setEdit(e);
                status = "Stems ready";
            });
        });
    }
    const String getName() const override { return "WaveConvert"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String &) override {}
    bool hasEditor() const override { return true; }
    AudioProcessorEditor *createEditor() override;
    void getStateInformation(MemoryBlock &data) override {
        MemoryOutputStream(data, false).writeString(folder.getFullPathName());
    }
    void setStateInformation(const void *data, int size) override {
        auto path = MemoryInputStream(data, (size_t)size, false).readString();
        if (!loading && !preference().existsAsFile() && File::isAbsolutePath(path))
            folder = File(path);
    }
};
