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
                          float, float, Slider::SliderStyle, Slider& slider) override
    {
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
    }

    void paint(Graphics& g) override
    {
        const auto s = processor.settings();
        drawLogo(g, 24, 33);
        text(g, "OpenAudioFix", { 71, 12, 154, 40 }, 24, ink, true);
        panel(g, { 229, 21, 58, 23 }, violet.withAlpha(0.10f), violet.withAlpha(0.27f), 6);
        text(g, "VOICE", { 229, 21, 58, 23 }, 13, violet, true, Justification::centred);

        const String titles[] { tr("Mains hum", u8"電流嗡聲"), tr("Plosives", u8"噴麥"), tr("Sibilance", u8"齒音") };
        const String notes[] { tr("Base + harmonics", u8"基頻與諧波"), tr("Low air bursts", u8"低頻氣流衝擊"),
                               tr("Harsh S sounds", u8"刺耳的高頻摩擦音") };
        for (int i = 0; i < 3; ++i)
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

        const bool lowRate = processor.sampleRateHz() > 0 && processor.sampleRateHz() < 12000;
        const auto hint = s.bypass ? tr("Bypassed. Listening to the original.", u8"已旁路，正在聽原音。")
            : lowRate && s.sibilance > 0 ? tr("Sibilance requires at least 12 kHz.", u8"齒音處理需要至少 12 kHz 的取樣率。")
            : s.difference ? tr("Hearing the original minus the processed signal.", u8"正在聽原音減去處理後的差異音。")
            : (s.mix == 0 || ((s.humHz == 0 || s.humAmount == 0) && s.plosive == 0 && s.sibilance == 0))
                 ? tr("Original signal. Choose a frequency or turn up a voice control.", u8"目前為原音。選擇電流頻率，或調整噴麥、齒音強度。")
                 : tr("Listening to the processed signal.", u8"正在聽處理後的聲音。");
        const auto colour = notice.isNotEmpty() ? (noticeError ? amber : mint)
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
        repaint(22, 348, 784, 145);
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
            || processor.usingB() != slotB.getToggleState())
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
            : result == Error::unsupportedModule
            ? tr("Use only mains hum, plosives and sibilance in this preset.", u8"此外掛只接受電流嗡聲、噴麥和齒音模組。")
            : result == Error::noRepair
            ? tr("Enable a repair before exporting a preset.", u8"請先啟用一項修復再匯出。")
            : tr("Check the preset name, JSON format and values (64 KB maximum).", u8"請檢查預設名稱、JSON 格式和參數，檔案上限 64 KB。");
        flash(message, true);
    }

    void chooseFile(bool save)
    {
        const auto initial = processor.settings();
        if (save && initial.humHz == 0 && initial.plosive == 0 && initial.sibilance == 0)
            return presetError(preset::Error::noRepair);

        const auto title = save ? tr("Export repair settings", u8"匯出修復設定")
                                : tr("Import repair settings", u8"匯入修復設定");
        chooser = std::make_unique<FileChooser>(title, File{}, "*.json", true, false, this);
        const auto flags = FileBrowserComponent::canSelectFiles
            | (save ? FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting
                    : FileBrowserComponent::openMode);
        SafePointer<Console> self(this);
        chooser->launchAsync(flags, [self, save, initial](const FileChooser& dialog)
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
                const auto result = preset::encode(initial, file.getFileNameWithoutExtension(), json);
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
