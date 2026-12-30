// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <memory>
#include <string>
#include <vector>
#include "Processor.h"
#include "gui/Gfx.hpp"
#include "gui/HexGui.hpp"

namespace visor
{
class VisorEditor : public juce::AudioProcessorEditor, public ambience::GuiHost, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit VisorEditor (VisorProcessor&);
    ~VisorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    float param (int k) const override;
    void beginEdit (int k) override;
    void setParam (int k, float v) override;
    void endEdit (int k) override;
    void programChanged (int p) override;
    void lockChanged (bool on) override;
    double sampleRate() const override;
    void setCursorHidden (bool hidden) override;
    void requestSize (int w, int h) override;
    bool hasNativeMenus() const override { return true; }
    bool showMenu (const std::vector<ambience::MenuItem>& items, double x, double y, double w, double h,
                   std::function<void (int)> done) override;
    std::string valueText (int k, double v) const override;
    float defaultValue (int k) const override;
    double centre (int k) const override;
    std::vector<std::string> choiceNames (int k) const override;
    bool option (int which) const override;
    void setOption (int which, bool on) override;
    std::string setupMessage() const override;
    void setupAction (int action, int index) override;
    ambience::ImportState importState() const override;
    std::string notice() const override;
    double loadingGlow() const override { return glow; }
    bool draggingFiles() const override { return dragOver; }
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void presetAction (bool save) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;
    ambience::PackState packState() const override;
    bool canBuildPack() const;
    void showProblem (const juce::String& message);
    void addFiles (const juce::Array<juce::File>& files);
    void removeSet (const juce::String& id);
    void followImports();

    ambience::HexGui& getGui() { return *gui; }
    void tick() { timerCallback(); }

private:
    void switchOnEqFor (int k);
    void timerCallback() override;
    void feed (const juce::MouseEvent& e, bool left, double wheel);
    void applyConstraints();
    void buildBank();
    juce::RangedAudioParameter* at (int k) const;
    void refreshBank();
    double balance() const;

    VisorProcessor& proc;
    std::vector<std::string> names, cats;
    std::vector<const char*> catPtrs;
    std::vector<ambience::BankProgram> programs;
    ambience::Bank bank {};
    std::shared_ptr<const Library> shown;
    std::vector<uint32_t> darkAccents, lightAccents;
    std::vector<ambience::BankSet> sets;
    juce::StringArray setIds;
    juce::String shownSetId;
    std::string lastNotice;
    double glow = 0, loadingSince = 0;
    int setsSeen = -1, importsSeen = 0, lastDesignW = 0;
    bool dragOver = false;
    std::array<juce::RangedAudioParameter*, ambience::GuiParams::kCount> params {};
    std::array<float, ambience::GuiMeters::kNum> meters {};
    ambience::Gfx gfx;
    std::unique_ptr<ambience::HexGui> gui;
    juce::Image image;
    ambience::GuiInput in;
    juce::MouseInputSource* dragSource = nullptr;
    juce::Point<float> hiddenAt;
    bool cursorHidden = false;
    std::array<float, ambience::GuiMeters::kBase + ambience::GuiMeters::kNum> lastSeen {};
    bool lastLock = false, lastLight = false;
    int lastColour = 0;
    double pixScale = 1.0;
    juce::LookAndFeel_V4 menuLook;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String problem;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VisorEditor)
};
}
