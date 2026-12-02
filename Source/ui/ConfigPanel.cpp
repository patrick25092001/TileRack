// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Overlays.h"
#include "OverlayCommon.h"
#include "ConfigTokeniser.h"

namespace tr::ui
{

namespace
{

using namespace overlay;

/** Unsaved text survives closing the panel (Escape may be handled by the editor before we see it), so reopening
    the config panel restores it. Shared like the config file itself. */
struct Draft
{
    juce::String text;              // empty = no draft
    juce::String baseText;          // the file text the draft was based on
};

Draft& getDraft()
{
    static Draft draft;
    return draft;
}

juce::String normaliseNewlines (const juce::String& s)
{
    return s.replace ("\r\n", "\n").replace ("\r", "\n");
}

//==============================================================================
class ConfigCodeEditor final : public juce::CodeEditorComponent
{
public:
    ConfigCodeEditor (juce::CodeDocument& doc, juce::CodeTokeniser* tokeniser)
        : juce::CodeEditorComponent (doc, tokeniser)
    {
    }

    std::function<bool (const juce::KeyPress&)> onKey;

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (onKey && onKey (key))
            return true;

        return juce::CodeEditorComponent::keyPressed (key);
    }
};

//==============================================================================
class ConfigPanel final : public PanelBase,
                          private juce::CodeDocument::Listener,
                          private RackSession::Listener,
                          private juce::Timer
{
public:
    ConfigPanel (RackSession& s, const Theme& t)
        : PanelBase (s, t),
          editor (document, &tokeniser),
          saveButton (t, "Save", std::nullopt, true),
          revertButton (t, "Revert"),
          openButton (t, "Open externally"),
          closeButton (t, {}, Icon::close)
    {
        setWantsKeyboardFocus (false);

        editor.setColourScheme (HyprConfTokeniser::makeColourScheme (theme));
        editor.setFont (theme.font (14.0f));
        editor.setLineNumbersShown (true);
        editor.setTabSize (4, true);
        editor.setScrollbarThickness (10);
        editor.onKey = [this] (const juce::KeyPress& k) { return handleKey (k); };
        addAndMakeVisible (editor);

        for (auto* b : { &saveButton, &revertButton, &openButton, &closeButton })
            addAndMakeVisible (*b);

        saveButton.onClick = [this] { save(); };
        revertButton.onClick = [this] { revert(); };
        openButton.onClick = [this] { openExternally(); };
        closeButton.onClick = [this] { closePanel(); };

        loadInitialText();

        document.addListener (this);
        session.addListener (this);

        parseNow();
    }

    ~ConfigPanel() override
    {
        session.removeListener (this);
        document.removeListener (this);

        // keep unsaved edits for the next time the panel opens
        auto& draft = getDraft();

        if (document.hasChangedSinceSavePoint())
            draft = { document.getAllContent(), fileTextAtLoad };
        else
            draft = {};
    }

    juce::Rectangle<int> getPreferredBounds (juce::Rectangle<int> desktopArea) const override
    {
        const auto w = juce::roundToInt ((float) desktopArea.getWidth() * 0.8f);
        const auto h = juce::roundToInt ((float) desktopArea.getHeight() * 0.8f);
        return placeInArea (desktopArea, juce::jmax (w, 480), juce::jmax (h, 320), 0.5f);
    }

    void panelOpened() override
    {
        focusRetries = 6;
        editor.grabKeyboardFocus();
        startTimerHz (8);
    }

    //==========================================================================
    void resized() override
    {
        auto area = getContentArea();
        headerArea = area.removeFromTop (58);
        footerArea = area.removeFromBottom (footerHeight());
        editorArea = area.reduced (1, 0);

        auto h = headerArea.reduced (16, 0);

        closeButton.setBounds (h.removeFromRight (28).withSizeKeepingCentre (28, 28));
        h.removeFromRight (12);

        for (auto* b : { &saveButton, &revertButton, &openButton })
        {
            const auto w = b->getIdealWidth();
            b->setBounds (h.removeFromRight (w).withSizeKeepingCentre (w, 28));
            h.removeFromRight (8);
        }

        // narrow panels: drop "Open externally" first
        openButton.setVisible (openButton.getX() > headerArea.getX() + 260);

        titleArea = h;
        editor.setBounds (editorArea);
    }

    void paint (juce::Graphics& g) override
    {
        PanelBase::paint (g);

        // header
        auto h = titleArea.toFloat();
        drawIcon (g, Icon::gear, { h.getX(), h.getCentreY() - 11.0f, 22.0f, 22.0f }, theme.accent, 1.8f);
        h.removeFromLeft (34.0f);

        const auto file = session.getConfigManager().getFile();
        const auto titleFont = theme.font (16.0f, true);
        const auto title = file.getFileName();

        g.setFont (titleFont);
        g.setColour (theme.text);
        g.drawText (title, juce::Rectangle<float> (h.getX(), h.getY() + 9.0f, h.getWidth(), 22.0f),
                    juce::Justification::centredLeft, false);

        auto x = h.getX() + textWidth (titleFont, title) + 12.0f;
        const auto chipFont = theme.font (11.0f);

        auto drawChip = [&] (const juce::String& text, juce::Colour colour)
        {
            const auto w = textWidth (chipFont, text) + 16.0f;

            if (x + w > h.getRight())
                return;

            const juce::Rectangle<float> r (x, h.getY() + 11.0f, w, 18.0f);
            g.setColour (colour.withAlpha (0.15f));
            g.fillRoundedRectangle (r, 9.0f);
            g.setColour (colour);
            g.setFont (chipFont);
            g.drawText (text, r, juce::Justification::centred, false);
            x += w + 6.0f;
        };

        if (document.hasChangedSinceSavePoint())
            drawChip ("modified", theme.warning);

        if (draftRestored)
            drawChip ("draft restored", theme.accent);

        if (changedOnDisk)
            drawChip ("changed on disk", theme.error);

        const auto pathFont = theme.font (11.0f);
        g.setFont (pathFont);
        g.setColour (theme.textFaint);
        g.drawText (ellipsize (pathFont, file.getFullPathName(), h.getWidth()),
                    juce::Rectangle<float> (h.getX(), h.getY() + 32.0f, h.getWidth(), 16.0f),
                    juce::Justification::centredLeft, false);

        g.setColour (theme.surfaceHover);
        g.fillRect (juce::Rectangle<int> (headerArea.getX(), headerArea.getBottom() - 1, headerArea.getWidth(), 1));
        g.fillRect (juce::Rectangle<int> (footerArea.getX(), footerArea.getY(), footerArea.getWidth(), 1));

        paintFooter (g);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        for (auto& [area, line] : messageHitAreas)
        {
            if (area.contains (e.position) && line > 0)
            {
                goToLine (line);
                return;
            }
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        bool overMessage = false;

        for (auto& [area, line] : messageHitAreas)
            overMessage = overMessage || (area.contains (e.position) && line > 0);

        setMouseCursor (overMessage ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

private:
    //== text ===================================================================================================
    void loadInitialText()
    {
        fileTextAtLoad = session.getConfigManager().getText();
        document.replaceAllContent (fileTextAtLoad);
        document.setSavePoint();
        document.clearUndoHistory();

        auto& draft = getDraft();

        if (draft.text.isNotEmpty() && normaliseNewlines (draft.text) != normaliseNewlines (fileTextAtLoad))
        {
            // Undo goes back to the file's text.
            document.newTransaction();
            document.replaceAllContent (draft.text);
            document.newTransaction();
            draftRestored = true;
            changedOnDisk = normaliseNewlines (draft.baseText) != normaliseNewlines (fileTextAtLoad);
        }

        editor.moveCaretToTop (false);
    }

    void save()
    {
        auto& manager = session.getConfigManager();
        const auto text = document.getAllContent();

        if (! manager.save (text))
        {
            session.postNotification ({ Notification::Kind::error,
                                        "Could not write " + manager.getFile().getFullPathName() });
            return;
        }

        fileTextAtLoad = manager.getText();
        document.setSavePoint();
        draftRestored = false;
        changedOnDisk = false;
        getDraft() = {};
        parseNow();
        repaint();
    }

    void revert()
    {
        fileTextAtLoad = session.getConfigManager().getText();

        const auto caret = editor.getCaretPos().getPosition();
        document.replaceAllContent (fileTextAtLoad);
        document.setSavePoint();
        editor.moveCaretTo (juce::CodeDocument::Position (document, juce::jmin (caret, document.getNumCharacters())), false);

        draftRestored = false;
        changedOnDisk = false;
        getDraft() = {};
        parseNow();
        repaint();
    }

    void openExternally()
    {
        const auto file = session.getConfigManager().getFile();

        if (! file.startAsProcess())
        {
           #if JUCE_WINDOWS
            juce::File ("C:\\Windows\\notepad.exe").startAsProcess (file.getFullPathName().quoted());
           #endif
        }
    }

    void goToLine (int oneBasedLine)
    {
        const auto line = juce::jlimit (0, juce::jmax (0, document.getNumLines() - 1), oneBasedLine - 1);
        juce::CodeDocument::Position start (document, line, 0);
        juce::CodeDocument::Position end (document, line, std::numeric_limits<int>::max() / 2);

        editor.grabKeyboardFocus();
        editor.moveCaretTo (start, false);
        editor.moveCaretTo (end, true);
        editor.scrollToLine (juce::jmax (0, line - 5));
    }

    //== parsing (debounced) ====================================================================================
    void codeDocumentTextInserted (const juce::String&, int) override   { documentChanged(); }
    void codeDocumentTextDeleted (int, int) override                    { documentChanged(); }

    void documentChanged()
    {
        parseDueAt = juce::Time::getMillisecondCounter() + 300;
        repaint (headerArea);

        if (! isTimerRunning())
            startTimerHz (8);
    }

    void parseNow()
    {
        parseDueAt = 0;

        const auto parsed = cfg::Config::parse (document.getAllContent());
        messages = parsed.messages;
        numBinds = (int) parsed.binds.size();
        numRules = (int) parsed.windowRules.size();

        const auto oldFooter = footerArea.getHeight();

        if (footerHeight() != oldFooter && ! getLocalBounds().isEmpty())
            resized();

        repaint();
    }

    int numErrors() const
    {
        return (int) std::count_if (messages.begin(), messages.end(), [] (const cfg::ConfigMessage& m) { return m.isError; });
    }

    int footerHeight() const
    {
        const auto shown = juce::jmin (3, (int) messages.size());
        const auto more = messages.size() > 3 ? 1 : 0;
        return 34 + (shown + more) * 20 + (shown > 0 ? 6 : 0);
    }

    void paintFooter (juce::Graphics& g)
    {
        messageHitAreas.clear();

        auto f = footerArea.reduced (16, 0).toFloat();
        auto summary = f.removeFromTop (34.0f);

        // right: key hints
        const auto hintsW = juce::jmin (330.0f, summary.getWidth() * 0.5f);
        drawKeyHints (g, theme, summary.removeFromRight (hintsW).withTrimmedLeft (8.0f),
                      { { "Ctrl+S", "save + reload" }, { "Esc", "close" } }, true);

        const auto errors = numErrors();
        const auto warnings = (int) messages.size() - errors;
        const auto font = theme.font (12.0f);

        juce::String text;
        juce::Colour colour;

        if (parseDueAt != 0)
        {
            text = utf8 ("checking\xe2\x80\xa6");
            colour = theme.textFaint;
        }
        else if (messages.empty())
        {
            text = "No errors";
            colour = theme.success;
        }
        else
        {
            if (errors > 0)
                text << errors << (errors == 1 ? " error" : " errors");

            if (warnings > 0)
                text << (errors > 0 ? ", " : "") << warnings << (warnings == 1 ? " warning" : " warnings");

            colour = errors > 0 ? theme.error : theme.warning;
        }

        g.setColour (colour);
        g.fillEllipse (summary.getX(), summary.getCentreY() - 3.5f, 7.0f, 7.0f);

        g.setFont (theme.font (12.0f, true));
        g.drawText (text, summary.withTrimmedLeft (15.0f), juce::Justification::centredLeft, false);

        const auto statsX = summary.getX() + 15.0f + textWidth (theme.font (12.0f, true), text) + 14.0f;
        g.setFont (font);
        g.setColour (theme.textFaint);
        g.drawText (juce::String (numBinds) + " binds" + utf8 ("  \xc2\xb7  ") + juce::String (numRules) + " rules",
                    juce::Rectangle<float> (statsX, summary.getY(), juce::jmax (0.0f, summary.getRight() - statsX),
                                            summary.getHeight()),
                    juce::Justification::centredLeft, true);

        // message lines (click to jump)
        const auto mouse = getMouseXYRelative().toFloat();
        const auto msgFont = theme.font (12.0f);

        for (size_t i = 0; i < messages.size() && i < 3; ++i)
        {
            const auto& m = messages[i];
            auto row = f.removeFromTop (20.0f);
            messageHitAreas.push_back ({ row, m.line });

            if (m.line > 0 && row.contains (mouse))
            {
                g.setColour (theme.surfaceHover.withAlpha (0.5f));
                g.fillRoundedRectangle (row.expanded (4.0f, 0.0f), 4.0f);
            }

            const auto kindColour = m.isError ? theme.error : theme.warning;
            drawIcon (g, Icon::warning, row.removeFromLeft (14.0f).withSizeKeepingCentre (13.0f, 13.0f), kindColour, 1.5f);
            row.removeFromLeft (8.0f);

            g.setFont (msgFont);
            g.setColour (kindColour);
            const auto lineText = m.line > 0 ? "line " + juce::String (m.line) : juce::String ("config");
            g.drawText (lineText, row.removeFromLeft (64.0f), juce::Justification::centredLeft, false);

            g.setColour (theme.text);
            g.drawText (ellipsize (msgFont, m.text, row.getWidth()), row, juce::Justification::centredLeft, false);
        }

        if (messages.size() > 3)
        {
            auto row = f.removeFromTop (20.0f).withTrimmedLeft (22.0f);
            g.setFont (msgFont);
            g.setColour (theme.textFaint);
            g.drawText ("+" + juce::String ((int) messages.size() - 3) + " more", row, juce::Justification::centredLeft, false);
        }
    }

    //== events =================================================================================================
    bool handleKey (const juce::KeyPress& key)
    {
        const auto code = key.getKeyCode();
        const auto mods = key.getModifiers();
        const auto letter = juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) code);

        if (code == juce::KeyPress::escapeKey)
        {
            closePanel();
            return true;
        }

        if (mods.isCtrlDown() && ! mods.isAltDown() && letter == 's')
        {
            save();
            return true;
        }

        return false;
    }

    void timerCallback() override
    {
        if (focusRetries > 0)
        {
            --focusRetries;

            if (isShowing() && ! editor.hasKeyboardFocus (true))
                editor.grabKeyboardFocus();
        }

        if (parseDueAt != 0 && juce::Time::getMillisecondCounter() >= parseDueAt)
            parseNow();

        if (focusRetries <= 0 && parseDueAt == 0)
            stopTimer();
    }

    // RackSession::Listener: the file was reloaded (our own save, or an external editor)
    void configChanged() override
    {
        const auto fileText = session.getConfigManager().getText();

        if (normaliseNewlines (fileText) == normaliseNewlines (document.getAllContent()))
        {
            fileTextAtLoad = fileText;
            document.setSavePoint();
            changedOnDisk = false;
        }
        else if (! document.hasChangedSinceSavePoint())
        {
            revert();       // untouched here: follow the file
        }
        else if (normaliseNewlines (fileText) != normaliseNewlines (fileTextAtLoad))
        {
            changedOnDisk = true;
        }

        repaint (headerArea);
    }

    //==========================================================================
    juce::CodeDocument document;
    HyprConfTokeniser tokeniser;
    ConfigCodeEditor editor;
    FlatButton saveButton, revertButton, openButton, closeButton;

    juce::String fileTextAtLoad;
    std::vector<cfg::ConfigMessage> messages;
    std::vector<std::pair<juce::Rectangle<float>, int>> messageHitAreas;
    int numBinds = 0, numRules = 0;
    juce::uint32 parseDueAt = 0;
    int focusRetries = 0;
    bool draftRestored = false, changedOnDisk = false;

    juce::Rectangle<int> headerArea, footerArea, editorArea, titleArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ConfigPanel)
};

} // namespace

std::unique_ptr<OverlayPanel> createConfigPanel (RackSession& session, const Theme& theme)
{
    return std::make_unique<ConfigPanel> (session, theme);
}

} // namespace tr::ui
