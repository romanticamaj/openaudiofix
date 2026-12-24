#include "Editor.h"
#include "Preset.h"

#include <cmath>
#include <memory>

namespace afix {
namespace {

using namespace juce;
using Tree = AudioProcessorValueTreeState;
using Rect = Rectangle<float>;
constexpr int width = 828, height = 504;
const Colour canvas { 0xff111217 }, surface { 0xff1b1d24 }, inset { 0xff13151b },
             edge { 0xff30333d }, ink { 0xfff0f1f6 }, quiet { 0xffa2a8b9 },
             violet { 0xffaa9aff }, mint { 0xff5be0c1 }, amber { 0xffffb76b };
const Colour colours[] { violet, mint, amber };

Font face(float size, bool strong = false)
{
    return Font(FontOptions(size, strong ? Font::bold : Font::plain));
}

void text(Graphics& g, const String& s, Rectangle<int> r, float size, Colour c,
          bool bold = false, Justification alignment = Justification::centredLeft)
{
    g.setColour(c);
    g.setFont(face(size, bold));
    g.drawFittedText(s, r, alignment, 1, 0.8f);
}

void lines(Graphics& g, const String& s, Rectangle<int> r, float size, Colour c)
{
    g.setColour(c);
    g.setFont(face(size));
    g.drawFittedText(s, r, Justification::topLeft, 3, 0.85f);
}

String clock(double seconds)
{
    const int whole = jmax(0, static_cast<int>(seconds));
    return String(whole / 60) + ":" + String(whole % 60).paddedLeft('0', 2);
}

void panel(Graphics& g, Rect bounds, Colour fill, Colour outline, float radius)
{
    g.setColour(fill);
    g.fillRoundedRectangle(bounds, radius);
    g.setColour(outline);
    g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);
}

void arc(Graphics& g, Point<float> centre, float radius, float from, float to, float stroke, Colour c)
{
    if (to <= from)
        return;
    Path path;
    path.addCentredArc(centre.x, centre.y, radius, radius, 0, from, to, true);
    g.setColour(c);
    g.strokePath(path, PathStrokeType(stroke, PathStrokeType::curved, PathStrokeType::rounded));
}

class VoiceSkin final : public LookAndFeel_V4
{
public:
    VoiceSkin()
    {
        setColour(PopupMenu::backgroundColourId, surface);
        setColour(PopupMenu::highlightedBackgroundColourId, Colour(0xff3c355d));
        setColour(PopupMenu::textColourId, ink);
        setColour(PopupMenu::highlightedTextColourId, Colours::white);
        setColour(ComboBox::textColourId, ink);
        setColour(ComboBox::outlineColourId, edge);
        setColour(ComboBox::backgroundColourId, inset);
        setColour(ComboBox::arrowColourId, quiet);
        setColour(TooltipWindow::backgroundColourId, Colour(0xff2a2e38));
        setColour(TooltipWindow::outlineColourId, edge);
        setColour(TooltipWindow::textColourId, ink);
    }

    void drawButtonBackground(Graphics& g, Button& b, const Colour& c, bool over, bool down) override
    {
        const auto accent = b.findColour(TextButton::textColourOnId);
        auto fill = b.getToggleState() ? accent.withAlpha(0.16f) : c;
        if (over || down)
            fill = fill.brighter(down ? 0.20f : 0.09f);
        const auto line = b.hasKeyboardFocus(false) ? ink : b.getToggleState() ? accent.withAlpha(0.6f) : edge;
        panel(g, b.getLocalBounds().toFloat(), fill, line, 6);
    }

    Font getTextButtonFont(TextButton&, int h) override { return face(h < 30 ? 13.0f : 14.0f, true); }
    Font getComboBoxFont(ComboBox&) override { return face(13, true); }

    void drawRotarySlider(Graphics& g, int x, int y, int w, int h, float amount,
                          float start, float end, Slider& slider) override
    {
        const auto area = Rectangle<int>(x, y, w, h).toFloat();
        const auto centre = area.getCentre();
        const float r = jmin(area.getWidth(), area.getHeight()) * 0.5f - 13;
        const float angle = start + (end - start) * amount;
        const auto tint = slider.findColour(Slider::rotarySliderFillColourId);
        const auto point = [&](float at, float distance) { return centre.getPointOnCircumference(distance, at); };

        for (int n = 0; n <= 40; ++n)
        {
            const auto t = start + (end - start) * n / 40.0f;
            const bool major = n % 10 == 0;
            g.setColour(t < angle ? tint.withAlpha(major ? 0.9f : 0.65f) : Colour(0xff4e5261));
            g.drawLine(Line<float>(point(t, r + 6), point(t, r + (major ? 12 : 9))), major ? 1.5f : 1.0f);
        }
        arc(g, centre, r, start, end, 5, Colour(0xff393d49));
        arc(g, centre, r, start, angle, 5, tint);

        const auto knob = area.withSizeKeepingCentre(2 * r - 17, 2 * r - 17);
        g.setColour(Colours::black.withAlpha(0.26f));
        g.fillEllipse(knob.translated(0, 3));
        g.setGradientFill(ColourGradient(Colour(0xff363946), centre.x, knob.getY(),
                                        Colour(0xff20212a), centre.x, knob.getBottom(), false));
        g.fillEllipse(knob);
        g.setColour(Colour(0xff444755));
        g.drawEllipse(knob.reduced(0.5f), 1);
        const auto notch = point(angle, r - 15);
        g.setColour(tint);
        g.fillEllipse(notch.x - 2.5f, notch.y - 2.5f, 5, 5);

        const auto percent = String(roundToInt(slider.getValue() * 100.0)) + "%";
        text(g, percent, area.toNearestInt(), 25, ink, true, Justification::centred);
        if (slider.hasKeyboardFocus(false))
            arc(g, centre, r + 1, start, end, 1, ink);
    }

    void drawLinearSlider(Graphics& g, int x, int y, int w, int h, float pos,
                          float, float, Slider::SliderStyle style, Slider& slider) override
    {
        if (style == Slider::LinearBar)
        {
            // A value field: the fill shows the position, the text on top says the value.
            const Rectangle<float> box(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
            g.setColour(inset);
            g.fillRoundedRectangle(box, 5);
            g.setColour(violet.withAlpha(0.32f));
            g.fillRoundedRectangle(box.withWidth(jlimit(0.0f, box.getWidth(), pos - x)), 5);
            g.setColour(slider.hasKeyboardFocus(false) ? ink : edge);
            g.drawRoundedRectangle(box.reduced(0.5f), 5, 1);
            return;
        }
        const float mid = y + h * 0.5f;
        g.setColour(Colour(0xff3b3e49));
        g.fillRoundedRectangle(static_cast<float>(x), mid - 2, static_cast<float>(w), 4, 2);
        g.setColour(violet);
        g.fillRoundedRectangle(static_cast<float>(x), mid - 2, jmax(0.0f, pos - x), 4, 2);
        g.setColour(ink);
        g.fillEllipse(pos - 6, mid - 6, 12, 12);
        if (slider.hasKeyboardFocus(false))
            g.drawEllipse(pos - 8, mid - 8, 16, 16, 1);
    }
};

void drawLogo(Graphics& g, int x, int y)
{
    constexpr int lengths[] { 10, 20, 30, 22, 16, 26, 32, 19, 11 };
    for (int i = 0; i < 9; ++i)
    {
        g.setColour(i == 1 ? violet : ink);
        const float length = static_cast<float>(lengths[i]);
        g.fillRoundedRectangle(static_cast<float>(x) + i * 4.0f, y - length * 0.5f, 2.75f, length, 1.38f);
    }
}

void symbol(Graphics& g, int index, int x, int y)
{
    const auto colour = colours[index];
    g.setColour(colour.withAlpha(0.12f));
    g.fillRoundedRectangle(Rect(static_cast<float>(x), static_cast<float>(y), 31, 31), 8);
    Path path;
    for (int i = 0; i <= 40; ++i)
    {
        const float t = i / 40.0f;
        const float phase = t * MathConstants<float>::twoPi;
        float v = std::sin(phase);
        if (index == 1)
            v = std::sin(phase * 2) * std::sin(phase * 0.5f);
        if (index == 2)
            v = 0.7f * std::sin(phase * 4.0f) + 0.36f * std::sin(phase * 7.0f);
        const Point<float> p(x + 5.5f + t * 20, y + 15.5f + v * 6);
        if (i == 0) path.startNewSubPath(p);
        else path.lineTo(p);
    }
    g.setColour(colour);
    g.strokePath(path, PathStrokeType(1.8f, PathStrokeType::curved, PathStrokeType::rounded));
}

class Console final : public Component, private Timer
{
public:
    explicit Console(VoicePlugin& owner) : processor(owner)
    {
        setLookAndFeel(&skin);
        initButton(slotA, violet);
        initButton(slotB, violet);
        initButton(copy, violet);
        slotA.setButtonText("A");
        slotB.setButtonText("B");
        slotA.onClick = [this] { processor.selectB(false); notice.clear(); refresh(); };
        slotB.onClick = [this] { processor.selectB(true); notice.clear(); refresh(); };
        copy.onClick = [this]
        {
            processor.copyToOther();
            flash(processor.usingB() ? tr("Copied B to A.", u8"已將 B 複製到 A。")
                                     : tr("Copied A to B.", u8"已將 A 複製到 B。"));
        };
        initButton(presets, violet);
        initButton(language, violet);
        initButton(bypass, amber);
        initButton(difference, mint);
        presets.onClick = [this] { selectPreset(); };
        language.onClick = [this] { processor.setChinese(!zh); localise(); };
        difference.setClickingTogglesState(true);
        bypass.setClickingTogglesState(true);
        differenceLink = std::make_unique<Tree::ButtonAttachment>(owner.parameters, id::difference, difference);
        bypassLink = std::make_unique<Tree::ButtonAttachment>(owner.parameters, id::bypass, bypass);
        const char* keys[] { id::hum, id::plosive, id::sibilance, id::mix };
        for (int i = 0; i < 4; ++i)
        {
            auto& dial = dials[i];
            dial.setSliderStyle(i == 3 ? Slider::LinearHorizontal : Slider::RotaryHorizontalVerticalDrag);
            dial.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
            dial.setRotaryParameters(MathConstants<float>::pi * 1.23f, MathConstants<float>::pi * 2.77f, true);
            dial.setColour(Slider::rotarySliderFillColourId, colours[i % 3]);
            dial.setWantsKeyboardFocus(true);
            dial.setMouseDragSensitivity(180);
            addAndMakeVisible(dial);
            links[i] = std::make_unique<Tree::SliderAttachment>(owner.parameters, keys[i], dial);
        }

        for (int i = 1; i <= 8; ++i)
            harmonics.addItem(String(i) + String::fromUTF8(u8"×"), i);
        addAndMakeVisible(harmonics);
        harmonicsLink = std::make_unique<Tree::ComboBoxAttachment>(owner.parameters, id::harmonics, harmonics);

        for (int group = 0; group < 3; ++group)
        {
            for (int j = 0; j < 3; ++j)
            {
                auto& button = options[group][j];
                initButton(button, colours[group]);
                button.onClick = [this, group, j]
                {
                    auto config = processor.settings();
                    if (group == 0)
                        config.humHz = j == 1 ? 50 : j == 2 ? 60 : 0;
                    else
                        (group == 1 ? config.plosive : config.sibilance) = j * 0.35f;
                    processor.applySettings(config);
                    refresh();
                };
            }
        }
        initButton(modeLive, violet);
        initButton(modeFull, violet);
        modeLive.onClick = [this] { setPlain(id::full, 0); notice.clear(); refresh(); };
        modeFull.onClick = [this] { setPlain(id::full, 1); notice.clear(); refresh(); };
        const char* switches[] { id::fullDeclip, id::fullGlitch, id::fullDenoise };
        for (int i = 0; i < 3; ++i)
        {
            initButton(repairs[i], mint);
            repairs[i].setClickingTogglesState(true);
            repairLinks[i] = std::make_unique<Tree::ButtonAttachment>(owner.parameters, switches[i], repairs[i]);
        }
        for (int j = 0; j < 4; ++j)
        {
            initButton(mains[j], violet);
            mains[j].onClick = [this, j] { setPlain(id::fullHum, static_cast<float>(j)); refresh(); };
        }
        for (int i = 1; i <= 8; ++i)
            fullHarmonics.addItem(String(i) + String::fromUTF8(u8"×"), i);
        addAndMakeVisible(fullHarmonics);
        fullHarmonicsLink = std::make_unique<Tree::ComboBoxAttachment>(owner.parameters, id::fullHarmonics, fullHarmonics);
        const char* levelKeys[] { id::fullHumAmount, id::fullMouth, id::fullPlosive, id::fullSibilance };
        for (int i = 0; i < 4; ++i)
        {
            levels[i].setSliderStyle(Slider::LinearHorizontal);
            levels[i].setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
            levels[i].setWantsKeyboardFocus(true);
            addAndMakeVisible(levels[i]);
            levelLinks[i] = std::make_unique<Tree::SliderAttachment>(owner.parameters, levelKeys[i], levels[i]);
        }
        for (int j = 0; j < 4; ++j)
        {
            initButton(speech[j], violet);
            speech[j].onClick = [this, j] { setPlain(id::fullSpeech, static_cast<float>(j)); refresh(); };
        }
        const char* timeKeys[] { id::fullPadBefore, id::fullPadAfter, id::fullMinGap };
        for (int i = 0; i < 3; ++i)
        {
            times[i].setSliderStyle(Slider::LinearBar);
            times[i].setColour(Slider::trackColourId, violet.withAlpha(0.35f));
            times[i].setColour(Slider::textBoxTextColourId, ink);
            times[i].setWantsKeyboardFocus(true);
            addAndMakeVisible(times[i]);
            timeLinks[i] = std::make_unique<Tree::SliderAttachment>(owner.parameters, timeKeys[i], times[i]);
            times[i].textFromValueFunction = [this, i](double v) { return timeLabel(i) + " " + String(roundToInt(v)) + " ms"; };
            times[i].valueFromTextFunction = [](const String& t) { return t.retainCharacters("0123456789").getDoubleValue(); };
        }
        initButton(modelFolder, amber);
        modelFolder.onClick = [this]
        {
            const auto folder = ModelStore::userFolder();
            if (folder.createDirectory().wasOk())
                folder.revealToUser();
        };
        initButton(modelGet, mint);
        modelGet.onClick = [this]
        {
            if (model.state == ModelStore::State::downloading)
                processor.cancelModelDownload();
            else
                processor.downloadModel();
            notice.clear();
            refresh();
        };
        initButton(capture, mint);
        initButton(again, violet);
        initButton(discard, amber);
        capture.onClick = [this] { toggleCapture(); };
        again.onClick = [this] { processor.repairAgain(); notice.clear(); refresh(); };
        discard.onClick = [this] { processor.clearStudio(); notice.clear(); refresh(); };

        setSize(width, height);
        localise();
        refresh();
        startTimerHz(30);
    }

    ~Console() override
    {
        stopTimer();
        chooser.reset();
        setLookAndFeel(nullptr);
    }

    void resized() override
    {
        slotA.setBounds(323, 17, 42, 33);
        slotB.setBounds(371, 17, 42, 33);
        copy.setBounds(419, 17, 74, 33);
        presets.setBounds(519, 17, 116, 33);
        language.setBounds(643, 17, 56, 33);
        bypass.setBounds(707, 17, 99, 33);
        harmonics.setBounds(198, 84, 60, 26);
        for (int i = 0; i < 3; ++i)
        {
            const int x = 22 + i * 266;
            dials[i].setBounds(x + 53, 130, 146, 146);
            for (int j = 0; j < 3; ++j)
                options[i][j].setBounds(x + 15 + j * 76, 284, 70, 32);
        }
        dials[3].setBounds(512, 382, 138, 26);
        difference.setBounds(666, 363, 123, 43);

        modeLive.setBounds(229, 17, 42, 33);
        modeFull.setBounds(273, 17, 42, 33);
        const auto row = [](int i) { return 73 + i * 25; };
        repairs[0].setBounds(230, row(0) + 2, 84, 22);
        repairs[1].setBounds(230, row(1) + 2, 84, 22);
        repairs[2].setBounds(230, row(6) + 2, 84, 22);
        modelGet.setBounds(320, row(6) + 2, 104, 22);
        modelFolder.setBounds(428, row(6) + 2, 98, 22);
        for (int j = 0; j < 4; ++j)
        {
            mains[j].setBounds(230 + j * 58, row(2) + 2, 54, 22);
            speech[j].setBounds(230 + j * 58, row(8) + 2, 54, 22);
        }
        fullHarmonics.setBounds(466, row(2) + 2, 60, 22);
        for (int i = 0; i < 4; ++i)
            levels[i].setBounds(230, row(levelRow[i]) + 2, 240, 22);
        for (int i = 0; i < 3; ++i)
            times[i].setBounds(230 + i * 100, row(9) + 2, 96, 22);
        capture.setBounds(570, 226, 220, 40);
        again.setBounds(570, 276, 106, 34);
        discard.setBounds(684, 276, 106, 34);
    }

    void paint(Graphics& g) override
    {
        const auto s = processor.settings();
        drawLogo(g, 24, 33);
        text(g, "OpenAudioFix", { 71, 12, 154, 40 }, 24, ink, true);

        if (full)
            paintFull(g);
        const String titles[] { tr("Mains hum", u8"電流嗡聲"), tr("Plosives", u8"噴麥"), tr("Sibilance", u8"齒音") };
        const String notes[] { tr("Base + harmonics", u8"基頻與諧波"), tr("Low air bursts", u8"低頻氣流衝擊"),
                               tr("Harsh S sounds", u8"刺耳的高頻摩擦音") };
        for (int i = 0; i < 3 && !full; ++i)
        {
            const int x = 22 + i * 266;
            panel(g, Rect(static_cast<float>(x), 68, 252, 265), surface, edge, 12);
            symbol(g, i, x + 16, 87);
            text(g, titles[i], { x + 58, 78, 114, 25 }, 18, ink, true);
            text(g, notes[i], { x + 58, 102, 146, 19 }, 13.5f, quiet);
        }

        panel(g, { 22, 348, 784, 86 }, surface, edge, 12);
        meter(g, tr("IN", u8"輸入"), 367, inPeak, violet);
        meter(g, tr("OUT", u8"輸出"), 391, outPeak, mint);
        g.setColour(edge);
        g.fillRect(490, 362, 1, 58);
        text(g, tr("Mix", u8"混合"), { 519, 359, 72, 23 }, 15, ink, true);
        text(g, String(roundToInt(s.mix * 100)) + "%", { 581, 359, 61, 23 }, 15, violet, true, Justification::centredRight);
        text(g, tr("Dry", u8"原音"), { 519, 403, 50, 19 }, 12.5f, quiet);
        text(g, tr("Wet", u8"處理後"), { 584, 403, 59, 19 }, 12.5f, quiet, false, Justification::centredRight);
        text(g, tr("Monitor", u8"試聽模式"), { 661, 407, 133, 19 }, 12.5f, quiet, false, Justification::centred);

        const bool lowRate = !full && processor.sampleRateHz() > 0 && processor.sampleRateHz() < 12000;
        const auto hint = full ? fullHint(s) : s.bypass ? tr("Bypassed. Listening to the original.", u8"已旁路，正在聽原音。")
            : lowRate && s.sibilance > 0 ? tr("Sibilance requires at least 12 kHz.", u8"齒音處理需要至少 12 kHz 的取樣率。")
            : s.difference ? tr("Hearing the original minus the processed signal.", u8"正在聽原音減去處理後的差異音。")
            : (s.mix == 0 || ((s.humHz == 0 || s.humAmount == 0) && s.plosive == 0 && s.sibilance == 0))
                 ? tr("Original signal. Choose a frequency or turn up a voice control.", u8"目前為原音。選擇電流頻率，或調整噴麥、齒音強度。")
                 : tr("Listening to the processed signal.", u8"正在聽處理後的聲音。");
        const auto colour = notice.isNotEmpty() ? (noticeError ? amber : mint)
                                               : full ? fullColour(s)
                                               : (s.bypass || lowRate ? amber : s.difference ? mint : violet);
        g.setColour(colour);
        g.fillEllipse(26, 463, 7, 7);
        text(g, notice.isEmpty() ? hint : notice, { 42, 448, 551, 36 }, 14, notice.isEmpty() ? quiet : colour);
        const int rate = processor.sampleRateHz();
        const auto sr = rate > 0 ? String(rate / 1000.0, rate % 1000 == 0 ? 0 : 1) + " kHz" : String();
        text(g, sr + (sr.isNotEmpty() ? "    /    " : "") + tr("Latency 0 samples", u8"延遲 0 樣本"),
             { 601, 448, 200, 36 }, 14, quiet, false, Justification::centredRight);
    }

private:
    VoicePlugin& processor;
    VoiceSkin skin;
    bool zh = false;
    TextButton slotA, slotB, copy, presets, language, bypass, difference, options[3][3];
    Slider dials[4];
    ComboBox harmonics;
    std::unique_ptr<Tree::SliderAttachment> links[4];
    std::unique_ptr<Tree::ButtonAttachment> bypassLink, differenceLink;
    std::unique_ptr<Tree::ComboBoxAttachment> harmonicsLink;
    std::unique_ptr<FileChooser> chooser;
    TooltipWindow tips { this, 600 };
    String notice;
    bool noticeError = false;
    int countdown = 0;
    float inPeak = 0, outPeak = 0;
    VoiceSettings lastSettings;
    int lastRate = 0;

    // Full repair.
    // Rows of the four strength sliders: hum reduction, mouth clicks, plosives, sibilance.
    static constexpr int levelRow[4] { 3, 4, 5, 7 };
    TextButton modeLive, modeFull, repairs[3], mains[4], speech[4], modelFolder, modelGet, capture, again, discard;
    Slider levels[4], times[3];
    std::unique_ptr<Tree::SliderAttachment> timeLinks[3];
    ComboBox fullHarmonics;
    std::unique_ptr<Tree::SliderAttachment> levelLinks[4];
    std::unique_ptr<Tree::ButtonAttachment> repairLinks[3];
    bool modelReady = false;
    ModelStore::Status model;
    std::unique_ptr<Tree::ComboBoxAttachment> fullHarmonicsLink;
    bool full = false, outdated = false;
    Studio::Status take;
    core::ChainSettings chain;
    int lastTick = -1;

    void setPlain(const char* key, float value)
    {
        auto* p = processor.parameters.getParameter(key);
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(value));
        p->endChangeGesture();
    }

    bool running() const { return take.state == Studio::State::armed || take.state == Studio::State::capturing; }

    void toggleCapture()
    {
        const auto now = processor.studioStatus();
        const bool busy = now.state == Studio::State::armed || now.state == Studio::State::capturing;
        const auto c = processor.fullSettings();
        if (!busy && !(c.declip || c.glitch || c.hum || c.mouth || c.plosive || c.denoise || c.sibilance || c.speech))
            return flash(tr("Turn on at least one repair first.", u8"請先啟用至少一項修復。"), true);
        if (!busy && c.denoise && !processor.denoiseReady())
            return flash(modelHelp(), true);
        setPlain(id::capture, busy ? 0.0f : 1.0f);
        notice.clear();
        refresh();
    }

    String moduleName(int index) const
    {
        const String names[] { tr("Declip", u8"削波修復"), tr("Glitch repair", u8"Glitch 修復"),
                               tr("Mains hum", u8"電流嗡聲"), tr("Mouth clicks", u8"嘴音"),
                               tr("Plosives", u8"噴麥"), tr("Background repair", u8"背景修復"),
                               tr("Sibilance", u8"齒音"), tr("Keep speech only", u8"只保留人聲") };
        return names[index];
    }

    String modelHelp() const
    {
        const auto now = processor.modelStatus();
        if (now.state == ModelStore::State::downloading)
            return tr("The model for background repair is still downloading.", u8"背景修復的模型檔還在下載中。");
        if (now.state == ModelStore::State::damaged)
            return tr("The model file is damaged. Press Download again.", u8"模型檔已損壞，請按「重新下載」。");
        return tr("Background repair needs its model file. Press Download model, or put the file in: ",
                  u8"背景修復需要模型檔。請按「下載模型」，或把檔案放到：")
            + ModelStore::userFolder().getFullPathName();
    }

    String timeLabel(int index) const
    {
        const String names[] { tr("Pre", u8"前"), tr("Post", u8"後"), tr("Gap", u8"停頓") };
        return names[index];
    }

    String problemText(Studio::Problem problem) const
    {
        using Problem = Studio::Problem;
        return problem == Problem::tooShort ? tr("The capture was shorter than a quarter of a second.", u8"擷取長度不足四分之一秒。")
            : problem == Problem::overflow ? tr("The computer could not keep up while capturing. Capture again.", u8"擷取時電腦來不及處理，請重新擷取。")
            : problem == Problem::noTimeline ? tr("This host reports no timeline position, which full repair needs.", u8"此宿主未提供時間軸位置，無法使用完整修復。")
            : problem == Problem::model ? modelHelp()
            : problem == Problem::modelDamaged ? tr("The model file is damaged. Press Download again.", u8"模型檔已損壞，請按「重新下載」。")
            : problem == Problem::missingTake ? tr("The repaired take of this session is not on this computer. Capture again.", u8"這台電腦上找不到此工作階段的修復結果，請重新擷取。")
            : tr("The repair failed on this audio.", u8"這段音訊修復失敗。");
    }

    String takeText() const
    {
        using State = Studio::State;
        const int percent = roundToInt(take.progress * 100.0f);
        switch (take.state)
        {
            case State::armed:
                return tr("Waiting for playback. Start the host at the beginning of the part.", u8"等待播放。請從段落開頭開始播放。");
            case State::capturing:
                return tr("Capturing ", u8"擷取中 ") + clock(take.seconds)
                     + tr(". Stop the host when the part has played.", u8"。段落播完後請停止播放。");
            case State::repairing:
                return tr("Repairing ", u8"修復中 ") + String(percent) + "%";
            case State::ready:
            {
                int total = 0;
                for (int n : take.fixes)
                    total += n;
                return tr("Repaired ", u8"已修復 ") + clock(take.startSeconds) + String::fromUTF8(u8" – ")
                     + clock(take.startSeconds + take.seconds) + tr(", ", u8"，") + String(total)
                     + tr(total == 1 ? " fix." : " fixes.", u8" 處。");
            }
            case State::failed:
                return problemText(take.problem);
            case State::empty:
                break;
        }
        return tr("Play the part once while capturing. The repair then plays in its place.",
                  u8"擷取時把段落完整播放一次，之後播放時會以修復結果取代。");
    }

    String fullHint(const VoiceSettings& s) const
    {
        using State = Studio::State;
        using Problem = Studio::Problem;
        if (s.bypass)
            return tr("Bypassed. Listening to the original.", u8"已旁路，正在聽原音。");
        if (take.state == State::ready)
        {
            if (take.mismatch)
                return tr("The sample rate or channel count changed. Capture again.", u8"取樣率或聲道數已變更，請重新擷取。");
            if (take.stale)
                return tr("The track no longer matches the capture. Capture again.", u8"音軌內容與擷取時不同，請重新擷取。");
            if (outdated)
                return take.hasCapture ? tr("Settings changed since the repair. Press Repair again.", u8"修復後設定已變更，請按「重新修復」。")
                                       : tr("Settings changed since the repair. Capture again to apply them.", u8"修復後設定已變更，請重新擷取以套用。");
            if (take.problem == Problem::tooLong)
                return tr("The capture stopped at the length limit. The rest plays unrepaired.", u8"擷取已達長度上限，其餘部分維持原音。");
            if (take.problem == Problem::storage)
                return tr("Could not save the take. It will be lost when the session closes.", u8"無法儲存修復結果，關閉工作階段後將遺失。");
            return s.difference ? tr("Hearing the original minus the repaired take.", u8"正在聽原音減去修復結果的差異音。")
                                : tr("Playing the repaired take. The result matches the offline app.", u8"正在播放修復結果，與離線版一致。");
        }
        if (take.state == State::failed)
            return problemText(take.problem);
        if (take.state == State::empty)
            return tr("Choose repairs, press Capture, then play the part once.", u8"選擇修復項目，按「擷取」，再把段落播放一次。");
        return takeText();
    }

    Colour fullColour(const VoiceSettings& s) const
    {
        using State = Studio::State;
        if (s.bypass || take.state == State::failed)
            return amber;
        if (take.state == State::ready)
            return take.mismatch || take.stale || outdated || take.problem != Studio::Problem::none ? amber : mint;
        return violet;
    }

    void paintFull(Graphics& g)
    {
        using State = Studio::State;
        panel(g, { 22, 68, 518, 265 }, surface, edge, 12);
        const String labels[] { moduleName(0), moduleName(1), moduleName(2), tr("Hum reduction", u8"嗡聲衰減量"),
                                moduleName(3), moduleName(4), moduleName(5), moduleName(6), moduleName(7),
                                tr("Speech margins", u8"人聲前後保留") };
        for (int i = 0; i < 10; ++i)
        {
            const int y = 73 + i * 25;
            const bool detail = i == 3 || i == 9;
            text(g, labels[i], { 38, y, 186, 25 }, 13.5f, detail ? quiet : ink, !detail);
            for (int n = 0; n < 4; ++n)
            {
                if (levelRow[n] != i)
                    continue;
                const bool on = levels[n].isEnabled() && levels[n].getValue() > 0;
                const auto value = on || n == 0 ? String(roundToInt(levels[n].getValue() * 100.0)) + "%" : tr("Off", u8"關閉");
                text(g, value, { 474, y, 52, 25 }, 13.5f, on ? violet : quiet, true, Justification::centredRight);
            }
            if (i == 6 && modelReady)
                text(g, tr("Model installed", u8"模型已安裝"), { 326, y, 200, 25 }, 12.5f, quiet, false, Justification::centredRight);
            if (i == 6 && model.state == ModelStore::State::downloading)
            {
                g.setColour(Colour(0xff3b3e49));
                g.fillRoundedRectangle(432, static_cast<float>(y) + 10, 94, 6, 3);
                g.setColour(mint);
                g.fillRoundedRectangle(432, static_cast<float>(y) + 10, 94 * jlimit(0.0f, 1.0f, model.progress), 6, 3);
            }
            if (i > 0)
            {
                g.setColour(edge.withAlpha(0.6f));
                g.fillRect(38, y, 488, 1);
            }
        }

        panel(g, { 554, 68, 252, 265 }, surface, edge, 12);
        text(g, tr("Capture and repair", u8"擷取與修復"), { 570, 78, 220, 24 }, 17, ink, true);
        lines(g, takeText(), { 570, 106, 220, 48 }, 13.5f, take.state == State::failed ? amber : quiet);
        if (take.state == State::repairing)
        {
            g.setColour(Colour(0xff3b3e49));
            g.fillRoundedRectangle(570, 170, 220, 6, 3);
            g.setColour(violet);
            g.fillRoundedRectangle(570, 170, 220 * jlimit(0.0f, 1.0f, take.progress), 6, 3);
        }
        else if (take.state == State::ready)
            for (int i = 0; i < Studio::moduleCount; ++i)
            {
                const int x = 570 + (i % 2) * 112, y = 155 + (i / 2) * 17;
                const int n = take.fixes[static_cast<size_t>(i)];
                text(g, moduleName(i), { x, y, 78, 17 }, 12, n > 0 ? ink : quiet);
                text(g, String(n), { x + 78, y, 26, 17 }, 12, n > 0 ? mint : quiet, true, Justification::centredRight);
            }
    }

    String tr(const char* en, const char* tw) const { return String::fromUTF8(zh ? tw : en); }

    void initButton(TextButton& b, Colour c)
    {
        b.setColour(TextButton::buttonColourId, inset);
        b.setColour(TextButton::textColourOffId, ink);
        b.setColour(TextButton::textColourOnId, c);
        addAndMakeVisible(b);
    }

    void meter(Graphics& g, const String& label, int y, float peak, Colour c)
    {
        const auto db = Decibels::gainToDecibels(peak, -60.0f);
        text(g, label, { 39, y - 5, 42, 21 }, 13, quiet, true);
        constexpr int bars = 65;
        for (int n = 0; n < bars; ++n)
        {
            const float level = -60 + (n + 1) * 60.0f / bars;
            const auto colour = level > -0.5f ? Colour(0xffff6569) : level > -6 ? amber : c;
            g.setColour(level <= db ? colour : Colour(0xff333644));
            g.fillRoundedRectangle(81.0f + n * 5, static_cast<float>(y), 3.5f, 11, 1);
        }
        const auto reading = db <= -60 ? String::fromUTF8(u8"−∞") : String(db, 1);
        text(g, reading, { 409, y - 5, 58, 21 }, 14, db > 0 ? amber : ink, true, Justification::centredRight);
        if (y == 391)
        {
            for (const int d : { -60, -48, -36, -24, -12, 0 })
                text(g, String(d), { 81 + ((d + 60) * 323 / 60) - 15, 404, 30, 20 },
                     11.5f, quiet, false, Justification::centred);
            text(g, "dBFS", { 410, 404, 57, 20 }, 12, quiet, false, Justification::centredRight);
        }
    }

    void localise()
    {
        zh = processor.usesChinese();
        slotA.setTooltip(tr("Compare using A. Keeps the current monitor mode.", u8"切換到 A，保留試聽模式。"));
        slotB.setTooltip(tr("Compare using B. Keeps the current monitor mode.", u8"切換到 B，保留試聽模式。"));
        copy.setTooltip(tr("Overwrite the other slot with the current repairs and mix.",
                           u8"以目前的修復設定和混合比例覆寫另一組。"));
        notice.clear();
        presets.setButtonText(tr("Presets", u8"預設") + String::fromUTF8(u8"   ▾"));
        presets.setTooltip(tr("Apply a starting point or exchange a JSON preset with OpenAudioFix.",
                              u8"套用起始設定，或與網頁版交換 JSON 預設。"));
        language.setButtonText(tr(u8"繁中", "EN"));
        language.setTooltip(tr("Switch to Traditional Chinese", u8"切換為英文"));
        bypass.setButtonText(tr("Bypass", u8"旁路"));
        bypass.setTooltip(tr("Hear the unprocessed signal", u8"直接聽原音"));
        difference.setButtonText(tr("Difference", u8"差異音"));
        difference.setTooltip(tr("Hear only the change at the current mix setting.", u8"只聽目前混合比例下的差異。"));
        harmonics.setTooltip(tr("Number of filtered tones, including the fundamental.", u8"包含基頻在內的濾除頻率數。"));
        harmonics.setTitle(tr("Harmonics", u8"諧波數"));
        dials[0].setTitle(tr("Hum reduction", u8"嗡聲衰減量"));
        dials[1].setTitle(tr("Plosives", u8"噴麥抑制"));
        dials[2].setTitle(tr("Sibilance", u8"齒音抑制"));
        dials[3].setTitle(tr("Mix", u8"混合比例"));
        dials[0].setTooltip(tr("Choose 50 or 60 Hz first. Listen for changes to sustained bass notes.",
                               u8"先選 50 或 60 Hz，留意低音樂器是否受影響。"));
        dials[1].setTooltip(tr("Soften short bursts of low-frequency wind.", u8"減輕噴麥時的低頻氣流聲。"));
        dials[2].setTooltip(tr("Reduce harsh high-frequency consonants.", u8"減輕刺耳的高頻子音。"));
        dials[3].setTooltip(tr("Blend the repaired signal with the original.", u8"調整原音與處理後的混合比例。"));
        modeLive.setButtonText(tr("Live", u8"即時"));
        modeLive.setTitle(tr("Live mode", u8"即時模式"));
        modeLive.setTooltip(tr("Zero-latency hum, plosive and sibilance control while you play.",
                               u8"播放時即時處理嗡聲、噴麥和齒音，零延遲。"));
        modeFull.setButtonText(tr("Full", u8"完整"));
        modeFull.setTitle(tr("Full repair mode", u8"完整修復模式"));
        modeFull.setTooltip(tr("Every repair of the offline app, with the same result. Needs one capture pass.",
                               u8"離線版的所有修復項目，結果相同。需先擷取一次。"));
        for (int i = 0; i < 3; ++i)
        {
            repairs[i].setTitle(tr("Full ", u8"完整 ") + moduleName(i == 2 ? 5 : i));
            repairs[i].setTooltip(i == 0 ? tr("Rebuild peaks flattened by too much input gain.", u8"重建因輸入增益過大而被削平的波峰。")
                                  : i == 1 ? tr("Fix ticks and skips from lost samples.", u8"修復掉樣本造成的爆音和跳音。")
                                  : tr("Remove steady background noise with a speech model. It runs on the processor and takes a while.",
                                       u8"用語音模型去除持續的背景噪音。以處理器運算，需要一些時間。"));
        }
        modelFolder.setButtonText(tr("Model folder", u8"模型資料夾"));
        modelFolder.setTitle("Model folder");
        modelFolder.setTooltip(tr("Open the folder the model file belongs in.", u8"開啟模型檔應該放置的資料夾。"));
        modelGet.setTitle("Download model");
        modelGet.setTooltip(tr("Download the model for background repair (206 MB) from the OpenAudioFix release page.",
                               u8"從 OpenAudioFix 的 release 頁面下載背景修復的模型檔（206 MB）。"));
        const String mainsText[] { tr("Off", u8"關閉"), tr("Auto", u8"自動"), "50 Hz", "60 Hz" };
        const char* mainsTitle[] { "Off", "Auto", "50 Hz", "60 Hz" };
        for (int j = 0; j < 4; ++j)
        {
            mains[j].setButtonText(mainsText[j]);
            mains[j].setTitle(String("Full hum ") + mainsTitle[j]);
        }
        const String speechText[] { tr("Off", u8"關閉"), tr("Low", u8"低"), tr("Mid", u8"中"), tr("High", u8"高") };
        const char* speechTitle[] { "Off", "Low", "Mid", "High" };
        for (int j = 0; j < 4; ++j)
        {
            speech[j].setButtonText(speechText[j]);
            speech[j].setTitle(String("Full speech ") + speechTitle[j]);
            if (j > 0)
                speech[j].setTooltip(tr("Silence everything that is not speech. Higher keeps quieter speech.",
                                        u8"把人聲以外的段落靜音。靈敏度越高，越能保留小聲的人聲。"));
        }
        const char* timeTitles[] { "Full speech lead-in", "Full speech tail", "Full shortest pause removed" };
        const String timeTips[] { tr("Time kept before each phrase.", u8"每段人聲之前保留的時間。"),
                                  tr("Time kept after each phrase.", u8"每段人聲之後保留的時間。"),
                                  tr("Pauses shorter than this stay in.", u8"比這更短的停頓會保留。") };
        for (int i = 0; i < 3; ++i)
        {
            times[i].setTitle(timeTitles[i]);
            times[i].setTooltip(timeTips[i]);
            times[i].updateText();
        }
        mains[1].setTooltip(tr("Find the mains frequency from the captured audio.", u8"從擷取的音訊偵測電流頻率。"));
        fullHarmonics.setTitle("Full harmonics");
        fullHarmonics.setTooltip(tr("Number of filtered tones, including the fundamental.", u8"包含基頻在內的濾除頻率數。"));
        const char* levelTitles[] { "Full hum reduction", "Full mouth clicks", "Full plosives", "Full sibilance" };
        for (int i = 0; i < 4; ++i)
        {
            levels[i].setTitle(levelTitles[i]);
            if (i > 0)
                levels[i].setTooltip(tr("Strength. 0% turns this repair off.", u8"強度。0% 表示關閉此修復。"));
        }
        again.setButtonText(tr("Repair again", u8"重新修復"));
        again.setTooltip(tr("Apply the current settings to the audio already captured.", u8"以目前設定重新修復已擷取的音訊。"));
        discard.setButtonText(tr("Clear", u8"清除"));
        discard.setTooltip(tr("Remove the capture and the repaired take.", u8"移除擷取內容和修復結果。"));
        for (int i = 0; i < 3; ++i)
        {
            options[i][0].setButtonText(tr("Off", u8"關閉"));
            options[i][1].setButtonText(i == 0 ? String("50 Hz") : tr("Light", u8"輕度"));
            options[i][2].setButtonText(i == 0 ? String("60 Hz") : tr("Strong", u8"較強"));
            for (int n = 0; n < 3; ++n)
            {
                auto& button = options[i][n];
                button.setTitle(dials[i].getTitle() + " " + button.getButtonText());
                if (i != 0)
                    button.setTooltip(dials[i].getTitle() + " " + String(n * 35) + "%");
            }
        }
        repaint();
    }

    void refresh()
    {
        const auto s = processor.settings();
        lastSettings = s;
        lastRate = processor.sampleRateHz();
        full = processor.fullMode();
        take = processor.studioStatus();
        chain = processor.fullSettings();
        outdated = take.state == Studio::State::ready && processor.repairOutdated();
        lastTick = tick();
        modeLive.setToggleState(!full, dontSendNotification);
        modeFull.setToggleState(full, dontSendNotification);
        for (auto* live : std::initializer_list<Component*> { &dials[0], &dials[1], &dials[2], &harmonics })
            live->setVisible(!full);
        for (auto& group : options)
            for (auto& option : group)
                option.setVisible(!full);
        for (auto* control : std::initializer_list<Component*> { &repairs[0], &repairs[1], &mains[0], &mains[1], &mains[2],
                 &mains[3], &fullHarmonics, &levels[0], &levels[1], &levels[2], &levels[3], &speech[0], &speech[1],
                 &speech[2], &speech[3], &times[0], &times[1], &times[2], &repairs[2], &capture, &again,
                 &discard })
            control->setVisible(full);
        const auto before = model;
        model = processor.modelStatus();
        modelReady = processor.denoiseReady();
        const bool fetching = model.state == ModelStore::State::downloading;
        modelGet.setVisible(full && !modelReady && !model.named);
        modelFolder.setVisible(full && !modelReady && !fetching);
        modelGet.setButtonText(fetching ? tr("Cancel ", u8"取消 ") + String(roundToInt(model.progress * 100.0f)) + "%"
                               : model.state == ModelStore::State::damaged ? tr("Download again", u8"重新下載")
                               : tr("Download model", u8"下載模型"));
        modelGet.setToggleState(fetching, dontSendNotification);
        if (before.state == ModelStore::State::downloading && !fetching)
        {
            using Failure = ModelStore::Failure;
            const bool installed = model.state == ModelStore::State::ready;
            notice = installed ? tr("The model is installed. Background repair is ready.", u8"模型已安裝，可以使用背景修復。")
                   : model.failure == Failure::network ? tr("The download failed. Check the connection and try again.", u8"下載失敗，請確認網路連線後再試一次。")
                   : model.failure == Failure::damaged ? tr("The downloaded file is not the published model. Nothing was installed.", u8"下載到的檔案與發布的模型不符，沒有安裝任何檔案。")
                   : model.failure == Failure::storage ? tr("Could not save the model. It needs 500 MB of free space.", u8"無法儲存模型檔，需要 500 MB 的可用空間。")
                   : tr("Download cancelled.", u8"已取消下載。");
            noticeError = !installed && model.failure != Failure::none;
            countdown = 200;
        }
        // A and B hold live settings.
        for (auto* control : std::initializer_list<Component*> { &slotA, &slotB, &copy })
            control->setEnabled(!full);
        const int mainsIndex = !chain.hum ? 0 : chain.humParams.frequency == "50" ? 2 : chain.humParams.frequency == "60" ? 3 : 1;
        for (int j = 0; j < 4; ++j)
            mains[j].setToggleState(j == mainsIndex, dontSendNotification);
        fullHarmonics.setEnabled(chain.hum);
        const int speechIndex = !chain.speech ? 0 : chain.speechParams.sensitivity == "low" ? 1
                              : chain.speechParams.sensitivity == "high" ? 3 : 2;
        for (int j = 0; j < 4; ++j)
            speech[j].setToggleState(j == speechIndex, dontSendNotification);
        for (auto& time : times)
        {
            time.setEnabled(chain.speech);
            time.setAlpha(chain.speech ? 1.0f : 0.45f);
        }
        levels[0].setEnabled(chain.hum);
        levels[0].setAlpha(chain.hum ? 1.0f : 0.45f);
        for (int i = 0; i < 3; ++i)
            repairs[i].setButtonText(repairs[i].getToggleState() ? tr("On", u8"開啟") : tr("Off", u8"關閉"));
        capture.setButtonText(running() ? tr("Stop and repair", u8"停止並修復") : tr("Capture", u8"擷取"));
        capture.setToggleState(running(), dontSendNotification);
        again.setEnabled(take.hasCapture && !running());
        discard.setEnabled(take.state != Studio::State::empty);
        const auto b = processor.usingB();
        slotA.setToggleState(!b, dontSendNotification);
        slotB.setToggleState(b, dontSendNotification);
        copy.setButtonText(String::fromUTF8(b ? u8"B → A" : u8"A → B"));
        for (int n = 0; n < 3; ++n)
        {
            const auto hz = n == 1 ? 50 : n == 2 ? 60 : 0;
            const float amount = n * 0.35f;
            options[0][n].setToggleState(s.humHz == hz, dontSendNotification);
            options[1][n].setToggleState(std::abs(s.plosive - amount) < 0.001f, dontSendNotification);
            options[2][n].setToggleState(std::abs(s.sibilance - amount) < 0.001f, dontSendNotification);
        }
        const bool hum = s.humHz != 0;
        dials[0].setEnabled(hum);
        dials[0].setAlpha(hum ? 1.0f : 0.45f);
        harmonics.setEnabled(hum);
        difference.setEnabled(!s.bypass);
        const auto sr = processor.sampleRateHz();
        const bool high = sr == 0 || sr >= 12000;
        dials[2].setEnabled(high);
        dials[2].setAlpha(high ? 1.0f : 0.45f);
        for (auto& b : options[2])
            b.setEnabled(high);
        if (full)
            repaint();
        else
            repaint(22, 348, 784, 145);
    }

    // Changes whenever the full repair display has something new to show.
    int tick() const
    {
        const auto now = processor.studioStatus();
        const auto c = processor.fullSettings();
        int h = static_cast<int>(now.state) + 7 * static_cast<int>(now.problem) + 64 * roundToInt(now.progress * 200.0f)
              + 64000 * (static_cast<int>(now.seconds) % 1000);
        h ^= (now.stale ? 1 << 27 : 0) ^ (now.mismatch ? 1 << 28 : 0) ^ (now.hasCapture ? 1 << 29 : 0)
           ^ (processor.fullMode() ? 1 << 30 : 0);
        const int settingsHash = c.declip + (c.denoise ? 524288 : 0) + 2 * c.glitch + 4 * c.hum + 8 * c.mouth + 16 * c.plosive + 32 * c.sibilance
            + 64 * c.humParams.harmonics + 1024 * c.humParams.strength + 131072 * (c.humParams.frequency == "50")
            + 262144 * (c.humParams.frequency == "60");
        const int speechHash = !c.speech ? 0 : 1 + (c.speechParams.sensitivity == "low") + 2 * (c.speechParams.sensitivity == "high")
            + 4 * c.speechParams.padBeforeMs + 4096 * c.speechParams.padAfterMs + 4194304 * (c.speechParams.minGapMs % 500)
            + 13 * c.speechParams.minGapMs;
        return h ^ (settingsHash * 31) ^ (c.mouthStrength * 7919) ^ (c.plosiveStrength * 104729) ^ (c.sibilanceStrength * 1299709)
             ^ (speechHash * 15485863)
             ^ (now.state == Studio::State::ready && processor.repairOutdated() ? 0x5a5a5a : 0)
             ^ modelTick();
    }

    int modelTick() const
    {
        const auto now = processor.modelStatus();
        return 977 * (static_cast<int>(now.state) + 5 * static_cast<int>(now.failure) + 32 * roundToInt(now.progress * 100.0f));
    }

    void timerCallback() override
    {
        if (zh != processor.usesChinese())
            localise();
        const bool expired = countdown > 0 && --countdown == 0;
        if (expired)
            notice.clear();
        const auto peaks = processor.readMeters();
        const auto decay = [](float v) { return v > 0.001f ? v * 0.91f : 0.0f; };
        const auto input = jmax(peaks.inputPeak, decay(inPeak));
        const auto output = jmax(peaks.outputPeak, decay(outPeak));
        const bool moved = input != inPeak || output != outPeak;
        inPeak = input;
        outPeak = output;
        const auto s = processor.settings();
        if (expired || s.humHz != lastSettings.humHz || s.humAmount != lastSettings.humAmount
            || s.plosive != lastSettings.plosive || s.sibilance != lastSettings.sibilance
            || s.mix != lastSettings.mix || s.bypass != lastSettings.bypass
            || s.difference != lastSettings.difference || processor.sampleRateHz() != lastRate
            || processor.usingB() != slotB.getToggleState() || tick() != lastTick)
            refresh();
        else if (moved)
            repaint(36, 360, 440, 50);
    }

    void flash(const String& message, bool isError = false)
    {
        notice = message;
        noticeError = isError;
        countdown = isError ? 200 : 110;
        refresh();
    }

    void selectPreset()
    {
        PopupMenu menu;
        menu.addSectionHeader(tr("Starting points", u8"起始設定"));
        menu.addItem(1, tr("Reset to original", u8"還原初始設定"));
        menu.addItem(2, tr("Spoken word", u8"口白"));
        menu.addItem(3, tr("Gentle de-ess", u8"輕度齒音抑制"));
        menu.addItem(4, tr("Voice + 50 Hz hum", u8"人聲及 50 Hz 嗡聲"));
        menu.addItem(5, tr("Voice + 60 Hz hum", u8"人聲及 60 Hz 嗡聲"));
        if (full)
            menu.addItem(8, tr("Full clean-up", u8"完整清理"));
        menu.addSeparator();
        menu.addItem(6, tr("Import JSON...", u8"匯入 JSON…"));
        menu.addItem(7, tr("Export JSON...", u8"匯出 JSON…"));
        SafePointer<Console> self(this);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(presets).withMinimumWidth(214),
            [self](int choice)
            {
                if (self == nullptr || choice == 0)
                    return;
                if (choice == 6 || choice == 7)
                {
                    self->chooseFile(choice == 7);
                    return;
                }
                if (self->full)
                {
                    core::ChainSettings c;
                    c.sibilance = choice != 1;
                    c.sibilanceStrength = choice == 3 ? 35 : choice == 8 ? 65 : 45;
                    c.plosive = choice != 1 && choice != 3;
                    c.plosiveStrength = choice == 8 ? 65 : 55;
                    c.hum = choice == 4 || choice == 5 || choice == 8;
                    c.humParams.frequency = choice == 4 ? "50" : choice == 5 ? "60" : "auto";
                    c.humParams.harmonics = choice == 8 ? 5 : 4;
                    c.declip = c.glitch = c.mouth = choice == 8;
                    self->processor.applyFullSettings(c);
                    self->notice.clear();
                    self->refresh();
                    return;
                }
                VoiceSettings s;
                if (choice == 3)
                    s.sibilance = 0.35f;
                if (choice == 2 || choice == 4 || choice == 5)
                {
                    s.plosive = 0.55f;
                    s.sibilance = 0.45f;
                    if (choice == 4 || choice == 5)
                    {
                        s.humHz = choice == 4 ? 50 : 60;
                        s.humAmount = 0.85f;
                    }
                }
                self->processor.applySettings(s);
                self->notice.clear();
                self->refresh();
            });
    }

    void presetError(preset::Error result)
    {
        using Error = preset::Error;
        const auto message = result == Error::autoFrequency
            ? tr("Pick 50 or 60 Hz in the web preset. Auto needs offline analysis.", u8"自動偵測需離線分析，請先在網頁預設選 50 或 60 Hz。")
            : result == Error::unsupportedModule && full
            ? tr("This preset names a repair the plug-in does not have.", u8"這份預設包含外掛沒有的修復項目。")
            : result == Error::unsupportedModule
            ? tr("Live mode takes mains hum, plosives and sibilance. Switch to Full for the rest.", u8"即時模式只接受電流嗡聲、噴麥和齒音，其餘請切換到完整模式。")
            : result == Error::noRepair
            ? tr("Enable a repair before exporting a preset.", u8"請先啟用一項修復再匯出。")
            : tr("Check the preset name, JSON format and values (64 KB maximum).", u8"請檢查預設名稱、JSON 格式和參數，檔案上限 64 KB。");
        flash(message, true);
    }

    void chooseFile(bool save)
    {
        const auto initial = processor.settings();
        const auto initialChain = processor.fullSettings();
        const bool whole = full;
        if (save && (whole ? !(initialChain.declip || initialChain.glitch || initialChain.hum || initialChain.mouth
                               || initialChain.plosive || initialChain.sibilance)
                           : initial.humHz == 0 && initial.plosive == 0 && initial.sibilance == 0))
            return presetError(preset::Error::noRepair);

        const auto title = save ? tr("Export repair settings", u8"匯出修復設定")
                                : tr("Import repair settings", u8"匯入修復設定");
        chooser = std::make_unique<FileChooser>(title, File{}, "*.json", true, false, this);
        const auto flags = FileBrowserComponent::canSelectFiles
            | (save ? FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting
                    : FileBrowserComponent::openMode);
        SafePointer<Console> self(this);
        chooser->launchAsync(flags, [self, save, initial, initialChain, whole](const FileChooser& dialog)
        {
            const auto file = dialog.getResult();
            if (self == nullptr || file == File{})
                return;
            if (save)
            {
                // Never change a user-confirmed path behind the native overwrite prompt.
                if (!file.hasFileExtension("json"))
                    return self->flash(self->tr("Save with a .json extension.", u8"請使用 .json 副檔名。"), true);
                String json;
                const auto result = whole ? preset::encodeChain(initialChain, file.getFileNameWithoutExtension(), json)
                                          : preset::encode(initial, file.getFileNameWithoutExtension(), json);
                if (result != preset::Error::none)
                    return self->presetError(result);
                if (!file.replaceWithText(json, false, false, "\n"))
                    return self->flash(self->tr("Could not save this preset.", u8"無法儲存預設。"), true);
                self->flash(self->tr("Repair settings saved. Mix and monitoring stay in the DAW.",
                                     u8"修復設定已儲存。混合比例和試聽模式只存於 DAW。"));
                return;
            }
            FileInputStream stream(file);
            MemoryBlock bytes;
            if (!stream.openedOk() || stream.getTotalLength() > preset::maxBytes
                || stream.readIntoMemoryBlock(bytes, static_cast<int>(preset::maxBytes + 1)) > preset::maxBytes)
                return self->presetError(preset::Error::invalid);
            if (whole)
            {
                core::ChainSettings parsedChain;
                const auto chainResult = preset::decodeChain(bytes, parsedChain);
                if (chainResult != preset::Error::none)
                    return self->presetError(chainResult);
                self->processor.applyFullSettings(parsedChain);
                return self->flash(self->tr("Repair settings loaded.", u8"已套用修復設定。"));
            }
            VoiceSettings parsed;
            const auto result = preset::decodeBytes(bytes, parsed);
            if (result != preset::Error::none)
                return self->presetError(result);
            self->processor.applySettings(parsed);
            self->flash(self->tr("Repair settings loaded. Mix set to 100%.", u8"已套用修復設定，混合比例為 100%。"));
        });
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Console)
};

class VoiceEditor final : public AudioProcessorEditor
{
public:
    explicit VoiceEditor(VoicePlugin& owner) : AudioProcessorEditor(owner), console(owner)
    {
        addAndMakeVisible(console);
        setResizable(true, true);
        setResizeLimits(704, 428, 1242, 756);
        if (auto* constrainer = getConstrainer())
            constrainer->setFixedAspectRatio(static_cast<double>(width) / height);
        setSize(width, height);
    }

    void paint(Graphics& g) override { g.fillAll(canvas); }
    void resized() override
    {
        console.setTransform(AffineTransform::scale(getWidth() / static_cast<float>(width),
                                                     getHeight() / static_cast<float>(height)));
    }

private:
    Console console;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoiceEditor)
};

} // namespace

juce::AudioProcessorEditor* makeVoiceEditor(VoicePlugin& processor)
{
    return new VoiceEditor(processor);
}
} // namespace afix
