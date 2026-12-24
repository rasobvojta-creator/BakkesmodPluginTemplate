#pragma once
#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/plugin/pluginwindow.h"
#include "bakkesmod/plugin/PluginSettingsWindow.h"
#include "bakkesmod/wrappers/GameObject/CarComponent/BoostWrapper.h"

#include <array>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

enum class ActiveModule
{
    Overview = 0,
    BoostRecovery = 1,
    FirstTouch = 2,
    PopReset = 3,
    NextTouch = 4
};

enum class TouchIntent
{
    Control = 0,
    PopUp = 1,
    ShotTL = 2,
    ShotTR = 3,
    ShotBL = 4,
    ShotBR = 5
};

enum class CoachSeverity
{
    Good = 0,
    Tip = 1,
    Warn = 2,
    Critical = 3
};

struct CoachTip
{
    CoachSeverity severity = CoachSeverity::Tip;
    ActiveModule module = ActiveModule::Overview;
    std::string title;
    std::string advice;
    std::string metricText;
    int quickDrill = -1; // -1 = bez akce, 1=ChaosBump, 2=FT Control, 3=FT Power, 4=PopReset, 5=NT Targets
};

struct RecoveryRecord
{
    float alignAngleDeg = 0.0f;
    float speedDelta = 0.0f;
    int grade = 0; // 0=BAD, 1=OK, 2=CLEAN
};

struct FirstTouchRecord
{
    int score = 0;
    float relSpeed = 0.0f;
    float distAt06s = 0.0f;
    float exitKmh = 0.0f;
    int touch2Ms = -1;
    bool isPower = false;
    int grade = 0; // 0=BAD, 1=OK, 2=GOOD
};

struct PopResetRecord
{
    float undersideAngleDeg = 0.0f;
    float relSpeed = 0.0f;
    int phase = 0; // 0=RISING, 1=APEX, 2=FALLING
    int popToResetMs = 0;
    float followUpKmh = -1.0f;
    int grade = 0; // 0=SKETCHY, 1=OK, 2=CLEAN
};

struct NextTouchRecord
{
    TouchIntent intent = TouchIntent::Control;
    int grade = 0; // 0=MISS, 1=CLOSE, 2=HIT
    float metricA = 0.0f;
    float metricB = 0.0f;
    float errRight = 0.0f; // + = doprava od terce, - = doleva
    float errUp = 0.0f;    // + = nahoru od terce, - = dolu
    int chainMs = -1;
};

struct SimResult
{
    std::vector<Vector> path;
    bool hasBounce = false;
    Vector bouncePos{ 0.f, 0.f, 0.f };
    float bounceEta = 0.0f;
    bool hasApex = false;
    Vector apexPos{ 0.f, 0.f, 0.f };
    float apexEta = 0.0f;
    bool hitsGoalPlane = false;
    Vector goalPos{ 0.f, 0.f, 0.f };
    float goalEta = 0.0f;
};

struct CsvRow
{
    std::string module;
    std::string eventName;
    float val1 = 0.0f;
    float val2 = 0.0f;
    float val3 = 0.0f;
    int grade = 0;
    std::string note;
};

class RLCoachSuite
    : public BakkesMod::Plugin::BakkesModPlugin
    , public BakkesMod::Plugin::PluginWindow
    , public BakkesMod::Plugin::PluginSettingsWindow
{
public:
    // BakkesModPlugin
    void onLoad() override;
    void onUnload() override;

    // PluginWindow (Interaktivni Dashboard pres F7 / togglemenu rlcoach_ui)
    void Render() override;
    std::string GetMenuName() override;
    std::string GetMenuTitle() override;
    void SetImGuiContext(uintptr_t ctx) override;
    bool ShouldBlockInput() override;
    bool IsActiveOverlay() override;
    void OnOpen() override;
    void OnClose() override;

    // PluginSettingsWindow (F2 -> Plugins -> RL Coach Suite)
    void RenderSettings() override;
    std::string GetPluginName() override;

private:
    // Hlavni smycka & kresleni
    void OnTick();
    void OnCarHitBall(CarWrapper caller, void* params, std::string eventName);
    void RenderCanvas(CanvasWrapper canvas);

    // Akce modulu (vzdy volane na game threadu!)
    void TriggerChaosBump();
    void SpawnFirstTouchFeed();
    void SpawnPopResetSetup();
    void SpawnNextTouchFeed();
    void PickNextIntentLocked();
    void TriggerActiveModuleSpawn();
    void ResetAllStats();
    void ResetModuleStats(ActiveModule mod);
    void ExportCsv();

    // Coaching Engine
    void RebuildFeedbackLocked();
    void PushToastLocked(const std::string& text, CoachSeverity sev);
