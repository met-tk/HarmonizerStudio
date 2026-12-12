#include "ToolbarComponent.h"
#include "CubaseTheme.h"
#include "../core/AppStateManager.h"
#include "../core/Localization.h"
#include "../core/ProjectFile.h"

namespace Harmonizer
{

//==============================================================================
// ViewSwitcherButton Implementation
//==============================================================================
ToolbarComponent::ViewSwitcherButton::ViewSwitcherButton()
    : juce::Button("ViewSwitch")
{
    setTooltip(juce::String::fromUTF8(u8"切换工作区视图 (轨道 / 卷帘 / 浮窗 / 分割)"));
}

void ToolbarComponent::ViewSwitcherButton::setViewMode(int layout)
{
    currentLayout = layout;
    repaint();
}

void ToolbarComponent::ViewSwitcherButton::paintButton(juce::Graphics& g, bool isMouseOver, bool isButtonDown)
{
    auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    if (isButtonDown)
        bounds = bounds.translated(0.0f, 0.5f);

    juce::Colour bgCol = CubaseTheme::buttonBackground();
    juce::Colour borderCol = CubaseTheme::borderSubtle();
    if (isButtonDown)
    {
        bgCol = bgCol.brighter(0.12f);
        borderCol = CubaseTheme::borderBright();
    }
    else if (isMouseOver)
    {
        bgCol = bgCol.brighter(0.06f);
        borderCol = CubaseTheme::borderBright();
    }

    g.setColour(bgCol);
    g.fillRoundedRectangle(bounds, 3.5f);

    g.setColour(borderCol);
    g.drawRoundedRectangle(bounds, 3.5f, 1.0f);

    auto contentArea = bounds.reduced(6.0f, 2.0f);
    auto iconArea = contentArea.removeFromLeft(16.0f);
    contentArea.removeFromLeft(4.0f);
    auto textArea = contentArea;

    DAWIcon icon = DAWIcon::ViewSplit;
    juce::String text = juce::String::fromUTF8(u8"分割视图");
    if (currentLayout == 1)
    {
        icon = DAWIcon::ViewArranger;
        text = juce::String::fromUTF8(u8"轨道视图");
    }
    else if (currentLayout == 2)
    {
        icon = DAWIcon::ViewPianoRoll;
        text = juce::String::fromUTF8(u8"卷帘视图");
    }
    else if (currentLayout == 3)
    {
        icon = DAWIcon::ViewDualWindow;
        text = juce::String::fromUTF8(u8"卷帘浮窗");
    }

    CubaseTheme::drawDAWIcon(g, icon, iconArea, isMouseOver ? CubaseTheme::accentCyan() : CubaseTheme::textPrimary());

    g.setFont(CubaseTheme::getFont(12.0f, false));
    g.setColour(isMouseOver ? CubaseTheme::textPrimary().brighter(0.15f) : CubaseTheme::textPrimary());
    g.drawText(text, textArea, juce::Justification::centred, false);
}


//==============================================================================
// VectorIconButton Implementation
//==============================================================================
ToolbarComponent::VectorIconButton::VectorIconButton(DAWIcon iconType, const juce::String& tooltipText)
    : juce::Button(tooltipText), type(iconType)
{
    if (tooltipText.isNotEmpty())
        setTooltip(tooltipText);
}

void ToolbarComponent::VectorIconButton::paintButton(juce::Graphics& g, bool isMouseOver, bool isButtonDown)
{
    auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    bool isToggled = getToggleState();

    juce::Colour bgCol = CubaseTheme::buttonBackground();
    juce::Colour borderCol = CubaseTheme::borderSubtle();
    juce::Colour iconCol = CubaseTheme::textSecondary();

    if (isToggled)
    {
        bgCol = CubaseTheme::accentCyan().withAlpha(0.20f);
        borderCol = CubaseTheme::accentCyan();
        iconCol = CubaseTheme::accentCyan().brighter(0.35f);
    }
    else if (isButtonDown)
    {
        bgCol = bgCol.brighter(0.12f);
        iconCol = CubaseTheme::textPrimary();
    }
    else if (isMouseOver)
    {
        bgCol = bgCol.brighter(0.06f);
        iconCol = CubaseTheme::textPrimary();
    }

    float corner = 3.5f;
    g.setColour(bgCol);
    g.fillRoundedRectangle(bounds, corner);

    g.setColour(borderCol);
    g.drawRoundedRectangle(bounds, corner, 1.0f);

    auto iconArea = bounds.reduced(bounds.getWidth() * 0.20f, bounds.getHeight() * 0.20f);
    CubaseTheme::drawDAWIcon(g, type, iconArea, iconCol, isToggled);
}


//==============================================================================
// DragMidiButton Implementation
//==============================================================================
ToolbarComponent::DragMidiButton::DragMidiButton(MidiModel& model, TrackModel*& trackModelRef)
    : midiModel(model), trackModel(trackModelRef)
{
    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    refreshText();
}

void ToolbarComponent::DragMidiButton::refreshText()
{
    const bool chinese = Localization::getInstance().getLanguage() == Language::SimplifiedChinese;
    setTooltip(chinese
        ? juce::String::fromUTF8(u8"按住并拖入 DAW（Cubase / Ableton / FL Studio）直接导出选区或当前片段 MIDI；单击可另存为 .mid 文件")
        : juce::String("Drag onto your DAW to export the selected notes or active clip as MIDI; click to save a .mid file."));
    repaint();
}

void ToolbarComponent::DragMidiButton::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    if (pressed)
        bounds = bounds.translated(0.0f, 0.5f);

    juce::Colour bgCol = CubaseTheme::buttonBackground();
    juce::Colour borderCol = CubaseTheme::accentCyan().withAlpha(0.55f);
    juce::Colour fgCol = CubaseTheme::textPrimary();
    if (pressed)
    {
        bgCol = bgCol.brighter(0.14f);
        borderCol = CubaseTheme::accentCyan();
    }
    else if (hovered)
    {
        bgCol = CubaseTheme::accentCyan().withAlpha(0.14f);
        borderCol = CubaseTheme::accentCyan();
        fgCol = CubaseTheme::accentCyan().brighter(0.35f);
    }

    g.setColour(bgCol);
    g.fillRoundedRectangle(bounds, 3.5f);
    g.setColour(borderCol);
    g.drawRoundedRectangle(bounds, 3.5f, 1.0f);

    auto content = bounds.reduced(6.0f, 4.0f);
    auto iconBox = content.removeFromLeft(14.0f);
    const float ix = iconBox.getX() + 1.0f;
    const float iy = iconBox.getCentreY() - 5.5f;
    g.setColour(hovered ? CubaseTheme::accentCyan() : CubaseTheme::textSecondary());
    g.drawRoundedRectangle(ix, iy, 9.0f, 11.0f, 1.5f, 1.2f);
    g.drawLine(ix + 5.0f, iy + 5.5f, ix + 12.0f, iy + 5.5f, 1.3f);
    g.drawLine(ix + 9.5f, iy + 3.2f, ix + 12.0f, iy + 5.5f, 1.3f);
    g.drawLine(ix + 9.5f, iy + 7.8f, ix + 12.0f, iy + 5.5f, 1.3f);

    content.removeFromLeft(4.0f);
    const bool chinese = Localization::getInstance().getLanguage() == Language::SimplifiedChinese;
    g.setFont(CubaseTheme::getFont(11.5f, true));
    g.setColour(fgCol);
    g.drawFittedText(chinese ? juce::String::fromUTF8(u8"拖拽 MIDI") : juce::String("Drag MIDI"),
                     content.toNearestInt(), juce::Justification::centred, 1);
}

void ToolbarComponent::DragMidiButton::mouseEnter(const juce::MouseEvent&)
{
    hovered = true;
    repaint();
}

void ToolbarComponent::DragMidiButton::mouseExit(const juce::MouseEvent&)
{
    hovered = false;
    pressed = false;
    repaint();
}

void ToolbarComponent::DragMidiButton::mouseDown(const juce::MouseEvent& e)
{
    dragStarted = false;
    pressed = e.mods.isLeftButtonDown();
    repaint();
}

juce::File ToolbarComponent::DragMidiButton::buildDragExportFile() const
{
    auto dir = AppStateManager::getAppDataDir().getChildFile("drag_export");
    juce::String baseName = midiModel.hasSelection() ? "Harmonizer_Selection" : "Harmonizer_Clip";
    if (!midiModel.hasSelection() && trackModel != nullptr)
    {
        if (const auto* clip = trackModel->getActiveClip())
        {
            const auto safe = clip->name.retainCharacters(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_- ");
            if (safe.trim().isNotEmpty())
                baseName = safe.trim().replaceCharacter(' ', '_');
        }
    }
    return dir.getChildFile(baseName + ".mid");
}

static void showMidiExportError(bool empty)
{
    juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon,
        tr("MIDI Export Failed"), empty ? tr("No unmuted notes in the selection or active clip.")
                                       : tr("The MIDI file could not be written."));
}

void ToolbarComponent::DragMidiButton::mouseDrag(const juce::MouseEvent& e)
{
    if (dragStarted || !e.mods.isLeftButtonDown() || e.getDistanceFromDragStart() < 4)
        return;

    dragStarted = true;
    pressed = false;
    repaint();

    const juce::File targetFile = buildDragExportFile();
    if (ProjectFile::exportSelectionOrActiveClipMidi(midiModel, trackModel, targetFile)
        && targetFile.existsAsFile())
    {
        juce::DragAndDropContainer::performExternalDragDropOfFiles(
            { targetFile.getFullPathName() }, false, this);
    }
    else
        showMidiExportError(!ProjectFile::hasExportableNotes(midiModel, trackModel));
}

void ToolbarComponent::DragMidiButton::mouseUp(const juce::MouseEvent& e)
{
    const bool wasPressed = pressed;
    pressed = false;
    repaint();
    if (!wasPressed || dragStarted || !getLocalBounds().contains(e.getPosition()))
        return;

    if (!ProjectFile::hasExportableNotes(midiModel, trackModel))
    {
        showMidiExportError(true);
        return;
    }
    juce::FileChooser chooser(
        Localization::getInstance().getLanguage() == Language::SimplifiedChinese
            ? juce::String::fromUTF8(u8"导出选中音符 / 活动片段为 MIDI")
            : juce::String("Export Selection / Active Clip MIDI"),
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile(buildDragExportFile().getFileName()), "*.mid");
    if (chooser.browseForFileToSave(true))
    {
        auto target = chooser.getResult();
        if (target != juce::File())
        {
            if (target.getFileExtension().isEmpty())
                target = target.withFileExtension("mid");
            if (!ProjectFile::exportSelectionOrActiveClipMidi(midiModel, trackModel, target))
                showMidiExportError(!ProjectFile::hasExportableNotes(midiModel, trackModel));
        }
    }
}


//==============================================================================
// ToolbarComponent Implementation
//==============================================================================
ToolbarComponent::ToolbarComponent(MidiModel& model,
                                   std::function<void()> onToggleView,
                                   std::function<void(juce::Component*)> onShowSectionsMenu,
                                   std::function<void()> onToggleLeftZone,
                                   std::function<void()> onToggleRightZone)
    : midiModel(model),
      toggleViewCallback(onToggleView),
      showSectionsMenuCallback(onShowSectionsMenu),
      toggleLeftZoneCallback(onToggleLeftZone),
      toggleRightZoneCallback(onToggleRightZone)
{
    midiModel.addListener(this);
    Localization::getInstance().addListener(this);
    CubaseTheme::addThemeListener(this);

    // 1. View Toggle with dynamic Cubase style vector icon & text
    updateViewButtonDisplay();
    btnToggleView.onClick = toggleViewCallback;
    addAndMakeVisible(btnToggleView);

    // 2. Editing Tools (Cubase 1, 3, 5, 8) with Vector Icons
    btnSelect.onClick = [this]() { midiModel.setCurrentTool(ToolType::Select); };
    btnSplit.onClick  = [this]() { midiModel.setCurrentTool(ToolType::Split); };
    btnErase.onClick  = [this]() { midiModel.setCurrentTool(ToolType::Erase); };
    btnDraw.onClick   = [this]() { midiModel.setCurrentTool(ToolType::Draw); };

    addAndMakeVisible(btnSelect);
    addAndMakeVisible(btnSplit);
    addAndMakeVisible(btnErase);
    addAndMakeVisible(btnDraw);
    updateToolHighlights();

    // 3. Snap Toggle
    btnSnapToggle.setButtonText(tr("Snap [J]"));
    btnSnapToggle.setColour(juce::ToggleButton::textColourId, CubaseTheme::textPrimary());
    btnSnapToggle.setToggleState(midiModel.isSnapEnabled(), juce::dontSendNotification);
    btnSnapToggle.onClick = [this]() { midiModel.setSnapEnabled(btnSnapToggle.getToggleState()); };
    addAndMakeVisible(btnSnapToggle);

    // 4. Snap Divisions
    snapCombo.onChange = [this]() {
        midiModel.setSnapDivision((SnapDivision)(snapCombo.getSelectedId() - 1));
    };
    addAndMakeVisible(snapCombo);

    // 5. Triplet Toggle
    btnTriplet.setButtonText(tr("Triplet"));
    btnTriplet.setColour(juce::ToggleButton::textColourId, CubaseTheme::textPrimary());
    btnTriplet.setToggleState(midiModel.isSnapTriplet(), juce::dontSendNotification);
    btnTriplet.onClick = [this]() {
        midiModel.setSnapTriplet(btnTriplet.getToggleState());
        updateSnapCombo();
    };
    addAndMakeVisible(btnTriplet);

    updateSnapCombo();

    // 6. Window Layout Controls (Cubase Left & Right Zone Toggles with vector icons)
    btnToggleLeftZone.setTooltip(juce::String::fromUTF8(u8"切换左侧检查器分区 (Toggle Left Zone)"));
    btnToggleLeftZone.onClick = [this]() {
        if (toggleLeftZoneCallback) toggleLeftZoneCallback();
    };
    addAndMakeVisible(btnToggleLeftZone);

    btnToggleRightZone.setTooltip(juce::String::fromUTF8(u8"切换右侧检查器分区 (Toggle Right Zone)"));
    btnToggleRightZone.onClick = [this]() {
        if (toggleRightZoneCallback) toggleRightZoneCallback();
    };
    addAndMakeVisible(btnToggleRightZone);

    // 7. Inspector Sections Menu Button
    btnInspectorSections.setButtonText(juce::String::fromUTF8(u8"分区管理"));
    btnInspectorSections.setColour(juce::TextButton::textColourOffId, CubaseTheme::textPrimary());
    btnInspectorSections.onClick = [this]() {
        if (showSectionsMenuCallback)
            showSectionsMenuCallback(&btnInspectorSections);
    };
    addAndMakeVisible(btnInspectorSections);

    // 7b. External Drag-and-Drop MIDI Export Button
    addAndMakeVisible(btnDragMidi);

    // 8. Multi-track visible in Piano Roll
    btnVisibleTracks.setButtonText(juce::String::fromUTF8(u8"显示轨道"));
    btnVisibleTracks.setTooltip(juce::String::fromUTF8(u8"选择在钢琴卷帘窗中并发显示的轨道 (Visible Tracks)"));
    btnVisibleTracks.setColour(juce::TextButton::textColourOffId, CubaseTheme::textPrimary());
    btnVisibleTracks.onClick = [this]() { showVisibleTracksMenu(); };
    addAndMakeVisible(btnVisibleTracks);

    // 9. Note Coloring Mode Combo
    coloringModeCombo.addItem(juce::String::fromUTF8(u8"调式自适应 (Scale Adaptive)"), 1);
    coloringModeCombo.addItem(juce::String::fromUTF8(u8"级数功能 (Degree Function)"), 2);
    coloringModeCombo.addItem(juce::String::fromUTF8(u8"统一蓝色 (Uniform Blue)"), 3);
    coloringModeCombo.addItem(juce::String::fromUTF8(u8"乐器轨颜色 (Instrument Track Color)"), 4);
    coloringModeCombo.addItem(juce::String::fromUTF8(u8"MIDI Part 颜色 (MIDI Part Color)"), 5);
    coloringModeCombo.setSelectedId((int)midiModel.getColoringMode() + 1, juce::dontSendNotification);
    coloringModeCombo.onChange = [this]() {
        int id = coloringModeCombo.getSelectedId();
        midiModel.setColoringMode((ColoringMode)(id - 1));
    };
    coloringModeCombo.setTooltip(juce::String::fromUTF8(u8"音符着色方案 (Note Coloring Mode)"));
    addAndMakeVisible(coloringModeCombo);

    // 10. Follow Playhead Mode Combo
    followPlayheadCombo.addItem(juce::String::fromUTF8(u8"光标: 不追踪"), 1);
    followPlayheadCombo.addItem(juce::String::fromUTF8(u8"光标: 翻页追踪"), 2);
    followPlayheadCombo.addItem(juce::String::fromUTF8(u8"光标: 开头追踪"), 3);
    followPlayheadCombo.addItem(juce::String::fromUTF8(u8"光标: 居中追踪"), 4);
    followPlayheadCombo.setSelectedId((int)midiModel.getPlayheadFollowMode() + 1, juce::dontSendNotification);
    followPlayheadCombo.onChange = [this]() {
        int id = followPlayheadCombo.getSelectedId();
        midiModel.setPlayheadFollowMode((PlayheadFollowMode)(id - 1));
    };
    followPlayheadCombo.setTooltip(juce::String::fromUTF8(u8"播放跟随光标模式 (Follow Playhead / Auto-Scroll)"));
    addAndMakeVisible(followPlayheadCombo);

    themeChanged();
}

ToolbarComponent::~ToolbarComponent()
{
    CubaseTheme::removeThemeListener(this);
    Localization::getInstance().removeListener(this);
    midiModel.removeListener(this);
}

void ToolbarComponent::themeChanged()
{
    btnSnapToggle.setColour(juce::ToggleButton::textColourId, CubaseTheme::textPrimary());
    btnTriplet.setColour(juce::ToggleButton::textColourId, CubaseTheme::textPrimary());

    btnInspectorSections.setColour(juce::TextButton::buttonColourId, CubaseTheme::buttonBackground());
    btnInspectorSections.setColour(juce::TextButton::textColourOffId, CubaseTheme::textPrimary());

    btnVisibleTracks.setColour(juce::TextButton::buttonColourId, CubaseTheme::buttonBackground());
    btnVisibleTracks.setColour(juce::TextButton::textColourOffId, CubaseTheme::textPrimary());

    btnToggleView.setColour(juce::TextButton::buttonColourId, CubaseTheme::buttonBackground());
    btnToggleView.setColour(juce::TextButton::textColourOffId, CubaseTheme::textPrimary());

    snapCombo.setColour(juce::ComboBox::backgroundColourId, CubaseTheme::inputBackground());
    snapCombo.setColour(juce::ComboBox::textColourId, CubaseTheme::textPrimary());
    snapCombo.setColour(juce::ComboBox::outlineColourId, CubaseTheme::borderSubtle());
    snapCombo.setColour(juce::ComboBox::arrowColourId, CubaseTheme::textSecondary());

    coloringModeCombo.setColour(juce::ComboBox::backgroundColourId, CubaseTheme::inputBackground());
    coloringModeCombo.setColour(juce::ComboBox::textColourId, CubaseTheme::textPrimary());
    coloringModeCombo.setColour(juce::ComboBox::outlineColourId, CubaseTheme::borderSubtle());
    coloringModeCombo.setColour(juce::ComboBox::arrowColourId, CubaseTheme::textSecondary());

    followPlayheadCombo.setColour(juce::ComboBox::backgroundColourId, CubaseTheme::inputBackground());
    followPlayheadCombo.setColour(juce::ComboBox::textColourId, CubaseTheme::textPrimary());
    followPlayheadCombo.setColour(juce::ComboBox::outlineColourId, CubaseTheme::borderSubtle());
    followPlayheadCombo.setColour(juce::ComboBox::arrowColourId, CubaseTheme::textSecondary());

    followPlayheadCombo.repaint();
    coloringModeCombo.repaint();
    snapCombo.repaint();
    btnToggleLeftZone.repaint();
    btnToggleRightZone.repaint();
    btnDragMidi.repaint();
    btnSelect.repaint();
    btnSplit.repaint();
    btnErase.repaint();
    btnDraw.repaint();
    sendLookAndFeelChange();
    repaint();
}

void ToolbarComponent::setViewMode(int layout)
{
    currentViewLayout = layout;
    updateViewButtonDisplay();
}

void ToolbarComponent::setZoneStates(bool leftVisible, bool rightVisible)
{
    btnToggleLeftZone.setToggleState(leftVisible, juce::dontSendNotification);
    btnToggleRightZone.setToggleState(rightVisible, juce::dontSendNotification);
    repaint();
}

void ToolbarComponent::updateViewButtonDisplay()
{
    btnToggleView.setViewMode(currentViewLayout);
}


void ToolbarComponent::updateToolHighlights()
{
    auto activeTool = midiModel.getCurrentTool();
    btnSelect.setToggleState(activeTool == ToolType::Select, juce::dontSendNotification);
    btnSplit.setToggleState(activeTool == ToolType::Split, juce::dontSendNotification);
    btnErase.setToggleState(activeTool == ToolType::Erase, juce::dontSendNotification);
    btnDraw.setToggleState(activeTool == ToolType::Draw, juce::dontSendNotification);

    if (activeTool == ToolType::Select) btnSelect.toFront(false);
    else if (activeTool == ToolType::Split) btnSplit.toFront(false);
    else if (activeTool == ToolType::Erase) btnErase.toFront(false);
    else if (activeTool == ToolType::Draw) btnDraw.toFront(false);

    repaint();
}


void ToolbarComponent::languageChanged()
{
    updateViewButtonDisplay();
    btnSnapToggle.setButtonText(tr("Snap [J]"));
    btnTriplet.setButtonText(tr("Triplet"));
    btnInspectorSections.setButtonText(juce::String::fromUTF8(u8"分区管理"));
    btnDragMidi.refreshText();
    repaint();
}

void ToolbarComponent::toolChanged()
{
    updateToolHighlights();
}

void ToolbarComponent::updateSnapCombo()
{
    snapCombo.clear(juce::dontSendNotification);
    if (midiModel.isSnapTriplet())
    {
        snapCombo.addItem("1/2 Triplet", (int)SnapDivision::Half + 1);
        snapCombo.addItem("1/4 Triplet", (int)SnapDivision::Quarter + 1);
        snapCombo.addItem("1/8 Triplet", (int)SnapDivision::Eighth + 1);
        snapCombo.addItem("1/16 Triplet", (int)SnapDivision::Sixteenth + 1);
        snapCombo.addItem("1/32 Triplet", (int)SnapDivision::ThirtySecond + 1);
        snapCombo.addItem("1/64 Triplet", (int)SnapDivision::SixtyFourth + 1);
    }
    else
    {
        snapCombo.addItem("1/1 Bar", (int)SnapDivision::Bar + 1);
        snapCombo.addItem("1/2 Note", (int)SnapDivision::Half + 1);
        snapCombo.addItem("1/4 Note", (int)SnapDivision::Quarter + 1);
        snapCombo.addItem("1/8 Note", (int)SnapDivision::Eighth + 1);
        snapCombo.addItem("1/16 Note", (int)SnapDivision::Sixteenth + 1);
        snapCombo.addItem("1/32 Note", (int)SnapDivision::ThirtySecond + 1);
        snapCombo.addItem("1/64 Note", (int)SnapDivision::SixtyFourth + 1);
    }
    snapCombo.setSelectedId((int)midiModel.getSnapDivision() + 1, juce::dontSendNotification);
}

void ToolbarComponent::projectSettingsChanged()
{
    btnSnapToggle.setToggleState(midiModel.isSnapEnabled(), juce::dontSendNotification);
    btnTriplet.setToggleState(midiModel.isSnapTriplet(), juce::dontSendNotification);
    updateSnapCombo();
    coloringModeCombo.setSelectedId((int)midiModel.getColoringMode() + 1, juce::dontSendNotification);
    followPlayheadCombo.setSelectedId((int)midiModel.getPlayheadFollowMode() + 1, juce::dontSendNotification);
}

void ToolbarComponent::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds();
    g.setColour(CubaseTheme::toolbarBackground());
    g.fillRect(bounds);

    g.setColour(CubaseTheme::borderSubtle());
    g.drawHorizontalLine(bounds.getBottom() - 1, 0.0f, (float)bounds.getWidth());
}

void ToolbarComponent::resized()
{
    auto area = getLocalBounds().reduced(6, 6);
    const bool compact = getWidth() < 1200;
    const int gap = compact ? 4 : 6;
    const int groupGap = compact ? 6 : 12;

    // Right side first so critical actions never overlap left controls.
    btnInspectorSections.setBounds(area.removeFromRight(compact ? 72 : 82));
    area.removeFromRight(gap);
    btnToggleRightZone.setBounds(area.removeFromRight(compact ? 30 : 34));
    area.removeFromRight(compact ? 3 : 4);
    btnToggleLeftZone.setBounds(area.removeFromRight(compact ? 30 : 34));
    area.removeFromRight(gap);
    btnDragMidi.setBounds(area.removeFromRight(compact ? 82 : 92));
    area.removeFromRight(gap);

    auto placeLeft = [&area](juce::Component& comp, int desiredWidth) {
        if (area.getWidth() <= 0)
        {
            comp.setBounds(0, 0, 0, 0);
            return;
        }
        const int w = std::min(desiredWidth, area.getWidth());
        comp.setBounds(area.removeFromLeft(w));
    };
    auto takeLeftGap = [&area](int g) {
        area.removeFromLeft(std::min(g, area.getWidth()));
    };

    // 1. View switcher (Left)
    placeLeft(btnToggleView, compact ? 92 : 110);
    takeLeftGap(groupGap);

    // 2. Editing tools
    const int toolW = compact ? 30 : 32;
    const int toolGap = compact ? 2 : 3;
    placeLeft(btnSelect, toolW);
    takeLeftGap(toolGap);
    placeLeft(btnSplit, toolW);
    takeLeftGap(toolGap);
    placeLeft(btnErase, toolW);
    takeLeftGap(toolGap);
    placeLeft(btnDraw, toolW);
    takeLeftGap(groupGap);

    // 3. Snap & Quantize
    placeLeft(btnSnapToggle, compact ? 66 : 76);
    takeLeftGap(gap);
    placeLeft(snapCombo, compact ? 84 : 96);
    takeLeftGap(gap);
    placeLeft(btnTriplet, compact ? 60 : 70);
    takeLeftGap(groupGap);

    // Multi-track visibility in Piano Roll
    placeLeft(btnVisibleTracks, compact ? 72 : 82);
    takeLeftGap(gap);

    // Note Coloring Mode Combo
    placeLeft(coloringModeCombo, compact ? 118 : 145);
    takeLeftGap(gap);

    // Follow Playhead Mode Combo
    placeLeft(followPlayheadCombo, compact ? 104 : 125);
}

void ToolbarComponent::showVisibleTracksMenu()
{
    if (!trackModel) return;

    juce::PopupMenu menu;
    menu.addSectionHeader(juce::String::fromUTF8(u8"钢琴卷帘窗显示轨道"));

    std::vector<int> instrumentTrackIds;
    int idx = 1;
    for (auto& t : trackModel->getTracks())
    {
        if (t->getType() == TrackType::Instrument)
        {
            instrumentTrackIds.push_back(t->getId());
            bool isVis = trackModel->isPianoRollTrackVisible(t->getId());
            juce::String name = t->getName();
            if (name.isEmpty()) name = juce::String::fromUTF8(u8"乐器轨 ") + juce::String(idx);
            menu.addItem(idx, name, true, isVis);
            idx++;
        }
    }

    if (instrumentTrackIds.empty())
    {
        menu.addItem(9999, juce::String::fromUTF8(u8"(无可用乐器轨)"), false);
    }
    else
    {
        menu.addSeparator();
        menu.addItem(1001, juce::String::fromUTF8(u8"显示所有乐器轨"));
        menu.addItem(1002, juce::String::fromUTF8(u8"仅焦点/选中轨 (清除多显)"));
    }

    juce::Component::SafePointer<ToolbarComponent> safeThis(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&btnVisibleTracks),
        [this, safeThis, instrumentTrackIds](int result) {
            if (safeThis.getComponent() == nullptr) return;
            if (result <= 0 || !trackModel) return;

            if (result == 1001)
            {
                for (int trackId : instrumentTrackIds)
                    if (trackModel->getTrackById(trackId) != nullptr)
                        trackModel->setPianoRollTrackVisible(trackId, true);
            }
            else if (result == 1002)
            {
                trackModel->clearPianoRollVisibleTracks();
            }
            else if (result >= 1 && result <= (int)instrumentTrackIds.size())
            {
                int trackId = instrumentTrackIds[result - 1];
                if (trackModel->getTrackById(trackId) != nullptr)
                {
                    bool cur = trackModel->isPianoRollTrackVisible(trackId);
                    trackModel->setPianoRollTrackVisible(trackId, !cur);
                }
            }
        });
}

} // namespace Harmonizer
