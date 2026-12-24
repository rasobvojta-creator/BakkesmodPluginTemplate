#include "pch.h"
#include "plugin.h"
#include "IMGUI/imgui.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

BAKKESMOD_PLUGIN(RLCoachSuite, "RL Coach Suite", "2.0.0", PLUGINTYPE_FREEPLAY)

namespace
{
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kUnrealToRad = kPi / 32768.0f;
    constexpr float kRadToUnreal = 32768.0f / kPi;
    constexpr float kGravityZ = -650.0f;
    constexpr float kBallRadius = 92.75f;
    constexpr float kSupersonicSpeed = 2200.0f;
    constexpr float kBoostDrainPerSec = 33.333f;
    constexpr float kUuToKmh = 0.036f;

    constexpr float kSideWallX = 4096.0f;
    constexpr float kGoalPlaneY = 5120.0f;
    constexpr float kGoalHalfWidth = 893.0f;
    constexpr float kGoalHeight = 642.0f;
    constexpr float kCeilingZ = 2044.0f;
    constexpr float kRestitution = 0.60f;

    constexpr float kMinX = -3700.0f, kMaxX = 3700.0f;
    constexpr float kMinY = -4700.0f, kMaxY = 4700.0f;
    constexpr float kMinZ = 112.0f, kMaxZ = 1850.0f;
    constexpr size_t kMaxHistory = 20;

    template <typename T>
    T ClampVal(T v, T lo, T hi)
    {
        return (v < lo) ? lo : (v > hi ? hi : v);
    }

    float Dot(const Vector& a, const Vector& b)
    {
        return a.X * b.X + a.Y * b.Y + a.Z * b.Z;
    }

    Vector Normalize(const Vector& v)
    {
        const float m = v.magnitude();
        if (m < 0.0001f) return Vector(0.f, 0.f, 0.f);
        return Vector(v.X / m, v.Y / m, v.Z / m);
    }

    void GetBasisVectors(const Rotator& r, Vector& fwd, Vector& right, Vector& up)
    {
        const float p = static_cast<float>(r.Pitch) * kUnrealToRad;
        const float y = static_cast<float>(r.Yaw) * kUnrealToRad;
        const float rl = static_cast<float>(r.Roll) * kUnrealToRad;

        const float cp = std::cos(p), sp = std::sin(p);
        const float cy = std::cos(y), sy = std::sin(y);
        const float cr = std::cos(rl), sr = std::sin(rl);

        fwd = Vector(cp * cy, cp * sy, sp);
        right = Vector(sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp);
        up = Vector(-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp);
    }

    float ComputeAlignAngleDeg(const Vector& forward, const Vector& vel)
    {
        const float vMag = vel.magnitude();
        const float fMag = forward.magnitude();
        if (vMag < 100.0f || fMag < 0.001f) return 0.0f;
        const float cosA = ClampVal(Dot(forward, vel) / (fMag * vMag), -1.0f, 1.0f);
        const float angle = std::acos(cosA) * (180.0f / kPi);
        return (angle > 90.0f) ? (180.0f - angle) : angle;
    }

    Vector ClampArena(const Vector& p)
    {
        return Vector(ClampVal(p.X, kMinX, kMaxX), ClampVal(p.Y, kMinY, kMaxY), ClampVal(p.Z, kMinZ, kMaxZ));
    }

    Vector SolveBallisticVelocity(const Vector& start, const Vector& target, float t)
    {
        t = std::max(t, 0.35f);
        return Vector(
            (target.X - start.X) / t,
            (target.Y - start.Y) / t,
            (target.Z - start.Z - 0.5f * kGravityZ * t * t) / t
        );
    }

    bool IsShotIntent(TouchIntent intent)
    {
        return static_cast<int>(intent) >= 2;
    }

    const char* IntentName(TouchIntent intent)
    {
        switch (intent)
        {
        case TouchIntent::Control: return "CONTROL (SOFT)";
        case TouchIntent::PopUp:   return "POP UP";
        case TouchIntent::ShotTL:  return "SHOT -> TOP LEFT";
        case TouchIntent::ShotTR:  return "SHOT -> TOP RIGHT";
        case TouchIntent::ShotBL:  return "SHOT -> BOT LEFT";
        case TouchIntent::ShotBR:  return "SHOT -> BOT RIGHT";
        }
        return "TOUCH";
    }

    const char* CornerShortName(int idx)
    {
        static const char* kNames[4] = { "TOP LEFT", "TOP RIGHT", "BOT LEFT", "BOT RIGHT" };
        return kNames[ClampVal(idx, 0, 3)];
    }

    const char* PhaseLabel(int phase)
    {
        return (phase == 0) ? "RISING" : (phase == 1 ? "APEX" : "FALLING");
    }

    const char* ModuleName(int mod)
    {
        switch (mod)
        {
        case 0: return "OVERVIEW";
        case 1: return "BOOST & REC";
        case 2: return "FIRST TOUCH";
        case 3: return "POP RESET";
        case 4: return "NEXT TOUCH";
        }
        return "COACH";
    }

    std::string Fmt(float v, int p)
    {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(p) << v;
        return ss.str();
    }

    LinearColor GradeColorCanvas(int grade)
    {
        if (grade == 2) return LinearColor{ 70.f, 240.f, 130.f, 255.f };
        if (grade == 1) return LinearColor{ 255.f, 210.f, 75.f, 255.f };
        return LinearColor{ 255.f, 82.f, 82.f, 255.f };
    }

    ImVec4 SeverityColorImGui(CoachSeverity s)
    {
        switch (s)
        {
        case CoachSeverity::Critical: return ImVec4(1.00f, 0.34f, 0.34f, 1.0f);
        case CoachSeverity::Warn:     return ImVec4(1.00f, 0.78f, 0.25f, 1.0f);
        case CoachSeverity::Tip:      return ImVec4(0.35f, 0.82f, 1.00f, 1.0f);
        default:                      return ImVec4(0.35f, 0.94f, 0.54f, 1.0f);
        }
    }

    const char* SeverityTag(CoachSeverity s)
    {
        switch (s)
        {
        case CoachSeverity::Critical: return "CRITICAL";
        case CoachSeverity::Warn:     return "WARN";
        case CoachSeverity::Tip:      return "TIP";
        default:                      return "GOOD";
        }
    }
}

// =========================================================================
// Lifecycle
// =========================================================================

float RLCoachSuite::RandRange(float lo, float hi)
{
    std::uniform_real_distribution<float> dist(lo, hi);
    return dist(rng_);
}

void RLCoachSuite::onLoad()
{
    enabled_ = std::make_shared<bool>(true);
    showHud_ = std::make_shared<bool>(true);
    showToasts_ = std::make_shared<bool>(true);
    hudRight_ = std::make_shared<bool>(true);
    hudX_ = std::make_shared<float>(28.0f);
    hudY_ = std::make_shared<float>(240.0f);
    hudScale_ = std::make_shared<float>(1.0f);
    activeModule_ = std::make_shared<int>(0);

    brcPassive_ = std::make_shared<bool>(true);
    lowBoostMode_ = std::make_shared<bool>(false);
    lowBoostCap_ = std::make_shared<float>(36.0f);
    chaosMode_ = std::make_shared<bool>(false);
    chaosInterval_ = std::make_shared<float>(8.0f);

    ftMode_ = std::make_shared<int>(0);
    ftIntent_ = std::make_shared<int>(0);
    ftDifficulty_ = std::make_shared<float>(1.0f);
    ftAutoFeed_ = std::make_shared<bool>(false);
    ftAutoInterval_ = std::make_shared<float>(6.5f);
    ftShowMarker_ = std::make_shared<bool>(true);

    prMode_ = std::make_shared<int>(0);
    prMoveCar_ = std::make_shared<bool>(true);
    prDifficulty_ = std::make_shared<float>(1.0f);
    prShowGuides_ = std::make_shared<bool>(true);
    prAutoReset_ = std::make_shared<bool>(false);

    ntDrillMode_ = std::make_shared<int>(0);
    ntAttackDir_ = std::make_shared<int>(0);
    ntShowArc_ = std::make_shared<bool>(true);
    ntShowGoalBox_ = std::make_shared<bool>(true);
    ntAutoRotate_ = std::make_shared<bool>(true);
    ntTargetTol_ = std::make_shared<float>(250.0f);

    cvarManager->registerCvar("rlc_enabled", "1", "Zapnout RL Coach Suite", true, true, 0, true, 1).bindTo(enabled_);
    cvarManager->registerCvar("rlc_show_hud", "1", "Zobrazit Canvas HUD", true, true, 0, true, 1).bindTo(showHud_);
    cvarManager->registerCvar("rlc_show_toasts", "1", "Zobrazit live Coach toasty", true, true, 0, true, 1).bindTo(showToasts_);
    cvarManager->registerCvar("rlc_hud_right", "1", "HUD vpravo", true, true, 0, true, 1).bindTo(hudRight_);
    cvarManager->registerCvar("rlc_hud_x", "28", "HUD pozice X", true, true, 0, true, 2560).bindTo(hudX_);
    cvarManager->registerCvar("rlc_hud_y", "240", "HUD pozice Y", true, true, 0, true, 1440).bindTo(hudY_);
    cvarManager->registerCvar("rlc_hud_scale", "1.0", "Velikost HUD", true, true, 0.8f, true, 1.35f).bindTo(hudScale_);
    cvarManager->registerCvar("rlc_module", "0", "0=Overview, 1=BoostRec, 2=FirstTouch, 3=PopReset, 4=NextTouch", true, true, 0, true, 4).bindTo(activeModule_);

    cvarManager->registerCvar("rlc_brc_passive", "1", "Pasivni mereni boost/recovery", true, true, 0, true, 1).bindTo(brcPassive_);
    cvarManager->registerCvar("rlc_lowboost_mode", "0", "Low-Boost cap (Standard boost)", true, true, 0, true, 1).bindTo(lowBoostMode_);
    cvarManager->registerCvar("rlc_lowboost_cap", "36", "Max boost cap", true, true, 12, true, 100).bindTo(lowBoostCap_);
    cvarManager->registerCvar("rlc_chaos_mode", "0", "Chaos Bump", true, true, 0, true, 1).bindTo(chaosMode_);
    cvarManager->registerCvar("rlc_chaos_interval", "8", "Interval bumpu", true, true, 3, true, 25).bindTo(chaosInterval_);

    cvarManager->registerCvar("rlc_ft_mode", "0", "First Touch feed mode", true, true, 0, true, 4).bindTo(ftMode_);
    cvarManager->registerCvar("rlc_ft_intent", "0", "0=Control, 1=Power", true, true, 0, true, 1).bindTo(ftIntent_);
    cvarManager->registerCvar("rlc_ft_diff", "1.0", "First Touch obtiznost", true, true, 0.6f, true, 1.5f).bindTo(ftDifficulty_);
    cvarManager->registerCvar("rlc_ft_auto", "0", "First Touch auto-feed", true, true, 0, true, 1).bindTo(ftAutoFeed_);
    cvarManager->registerCvar("rlc_ft_interval", "6.5", "First Touch interval", true, true, 3.0f, true, 15.0f).bindTo(ftAutoInterval_);
    cvarManager->registerCvar("rlc_ft_marker", "1", "3D znacka nad micem", true, true, 0, true, 1).bindTo(ftShowMarker_);

    cvarManager->registerCvar("rlc_pr_mode", "0", "Pop Reset setup mode", true, true, 0, true, 4).bindTo(prMode_);
    cvarManager->registerCvar("rlc_pr_movecar", "1", "Premistit i auto", true, true, 0, true, 1).bindTo(prMoveCar_);
    cvarManager->registerCvar("rlc_pr_diff", "1.0", "Pop Reset obtiznost", true, true, 0.7f, true, 1.4f).bindTo(prDifficulty_);
    cvarManager->registerCvar("rlc_pr_guides", "1", "3D kriz pod micem + apex", true, true, 0, true, 1).bindTo(prShowGuides_);
    cvarManager->registerCvar("rlc_pr_autoreset", "0", "Auto-setup po pristani", true, true, 0, true, 1).bindTo(prAutoReset_);

    cvarManager->registerCvar("rlc_nt_mode", "0", "0=Coach, 1=Chain, 2=Targets", true, true, 0, true, 2).bindTo(ntDrillMode_);
    cvarManager->registerCvar("rlc_nt_dir", "0", "0=Auto, 1=Orange, 2=Blue", true, true, 0, true, 2).bindTo(ntAttackDir_);
    cvarManager->registerCvar("rlc_nt_arc", "1", "Draha + Bounce + Apex", true, true, 0, true, 1).bindTo(ntShowArc_);
    cvarManager->registerCvar("rlc_nt_goalbox", "1", "3D terc v brance", true, true, 0, true, 1).bindTo(ntShowGoalBox_);
    cvarManager->registerCvar("rlc_nt_autorotate", "1", "Menit ukol po doteku", true, true, 0, true, 1).bindTo(ntAutoRotate_);
    cvarManager->registerCvar("rlc_nt_tol", "250", "Tolerance terce (uu)", true, true, 120.f, true, 380.f).bindTo(ntTargetTol_);

    cvarManager->registerNotifier("rlc_spawn", [this](std::vector<std::string>) { TriggerActiveModuleSpawn(); }, "Spawn pro aktivni modul", PERMISSION_FREEPLAY);
    cvarManager->registerNotifier("rlc_bump", [this](std::vector<std::string>) { TriggerChaosBump(); }, "Okamzity recovery bump", PERMISSION_FREEPLAY);
    cvarManager->registerNotifier("rlc_next_call", [this](std::vector<std::string>) {
        std::lock_guard<std::mutex> lk(stateMutex_);
        PickNextIntentLocked();
    }, "Novy Next Touch ukol", PERMISSION_ALL);
    cvarManager->registerNotifier("rlc_reset", [this](std::vector<std::string>) { ResetAllStats(); }, "Reset vsech statistik", PERMISSION_ALL);
    cvarManager->registerNotifier("rlc_export_csv", [this](std::vector<std::string>) { ExportCsv(); }, "Ulozi session do CSV", PERMISSION_ALL);

    gameWrapper->HookEvent("Function Engine.GameViewportClient.Tick", [this](std::string) { OnTick(); });
    gameWrapper->HookEventWithCaller<CarWrapper>(
        "Function TAGame.Car_TA.EventHitBall",
        [this](CarWrapper caller, void*, std::string eventName) { OnCarHitBall(caller, nullptr, eventName); }
    );
    gameWrapper->RegisterDrawable([this](CanvasWrapper canvas) { RenderCanvas(canvas); });

    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        PickNextIntentLocked();
        RebuildFeedbackLocked();
    }

    cvarManager->log("RLCoachSuite v2.0 nacten. Otevri dashboard: togglemenu rlcoach_ui");
}

void RLCoachSuite::onUnload()
{
    gameWrapper->UnhookEvent("Function Engine.GameViewportClient.Tick");
    gameWrapper->UnhookEvent("Function TAGame.Car_TA.EventHitBall");
    gameWrapper->UnregisterDrawables();
}

// =========================================================================
// Reset & CSV Export
// =========================================================================

void RLCoachSuite::LogCsvLocked(const std::string& mod, const std::string& ev, float v1, float v2, float v3, int grade, const std::string& note)
{
    if (csvLog_.size() < 5000)
    {
        csvLog_.push_back(CsvRow{ mod, ev, v1, v2, v3, grade, note });
    }
}

void RLCoachSuite::ResetModuleStats(ActiveModule mod)
{
    std::lock_guard<std::mutex> lk(stateMutex_);
    if (mod == ActiveModule::BoostRecovery || mod == ActiveModule::Overview)
    {
        totalWastedBoost_ = 0.0f;
        totalWasteTime_ = 0.0f;
        supersonicTime_ = 0.0f;
        recHistory_.clear();
        hasLastRecovery_ = false;
        brcEvalLanding_ = false;
    }
    if (mod == ActiveModule::FirstTouch || mod == ActiveModule::Overview)
    {
        ftHistory_.clear();
        hasLastFt_ = false;
        ftStreak_ = 0;
        ftPhase_ = 0;
        ftWaitingTouch2_ = false;
    }
    if (mod == ActiveModule::PopReset || mod == ActiveModule::Overview)
    {
        prHistory_.clear();
        hasLastPr_ = false;
        prTotalAttempts_ = 0;
        prTotalResets_ = 0;
        prChainResets_ = 0;
        prPopRecorded_ = false;
        prResetActive_ = false;
        prWaitingFollowUp_ = false;
    }
    if (mod == ActiveModule::NextTouch || mod == ActiveModule::Overview)
    {
        ntHistory_.clear();
        hasLastNt_ = false;
        ntStreak_ = 0;
        ntChainStep_ = 0;
        ntHasPrevHit_ = false;
        ntEvalPhase_ = 0;
        ntCornerHits_.fill(0);
        ntCornerTotals_.fill(0);
        PickNextIntentLocked();
    }
    RebuildFeedbackLocked();
}

void RLCoachSuite::ResetAllStats()
{
    ResetModuleStats(ActiveModule::Overview);
    std::lock_guard<std::mutex> lk(stateMutex_);
    csvLog_.clear();
    cvarManager->log("RLCoachSuite: vsechny statistiky resetovany.");
}

void RLCoachSuite::ExportCsv()
{
    std::vector<CsvRow> snapshot;
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        snapshot = csvLog_;
    }

    if (snapshot.empty())
    {
        lastExportMsg_ = "Zatim nejsou zadna data k exportu.";
        return;
    }

    const std::filesystem::path outPath = gameWrapper->GetDataFolder() / "rlcoach_session.csv";
    std::ofstream file(outPath, std::ios::out | std::ios::trunc);
    if (!file.is_open())
    {
        lastExportMsg_ = "Nelze otevrit soubor pro zapis.";
        return;
    }

    file << "module,event,val1,val2,val3,grade,note\n";
    for (const auto& r : snapshot)
    {
        file << r.module << "," << r.eventName << ","
             << std::fixed << std::setprecision(2)
             << r.val1 << "," << r.val2 << "," << r.val3 << ","
             << r.grade << "," << r.note << "\n";
    }
    file.close();
    lastExportMsg_ = "Ulozeno (" + std::to_string(snapshot.size()) + " radku): " + outPath.string();
    cvarManager->log(lastExportMsg_);
}

// =========================================================================
// Coaching / Diagnostic Feedback Engine
// =========================================================================

void RLCoachSuite::PushToastLocked(const std::string& text, CoachSeverity sev)
{
    if (!showToasts_ || !*showToasts_) return;
    if (toastCooldown_ > 0.0f && text == lastToastMsg_) return;

    toastText_ = text;
    toastSeverity_ = sev;
    toastTimer_ = 4.6f;
    toastCooldown_ = 11.0f;
    lastToastMsg_ = text;
}

void RLCoachSuite::RebuildFeedbackLocked()
{
    coachTips_.clear();

    if (totalWastedBoost_ >= 45.0f)
    {
        CoachSeverity sev = (totalWastedBoost_ >= 120.0f) ? CoachSeverity::Critical : CoachSeverity::Warn;
        coachTips_.push_back(CoachTip{
            sev, ActiveModule::BoostRecovery,
            "Spalujes boost pri supersonicu",
            "Jakmile auto chytne fialove/bile trail stopy, pust boost. Staci drzet plyn, pri letu lehce tapovat.",
            "Vyhozeno: " + std::to_string(static_cast<int>(totalWastedBoost_)) + " boostu (" + Fmt(totalWasteTime_, 1) + " s)",
            1
        });
    }

    if (recHistory_.size() >= 4)
    {
        float sumAng = 0.f, sumDelta = 0.f;
        int cleanCnt = 0;
        for (const auto& r : recHistory_)
        {
            sumAng += r.alignAngleDeg;
            sumDelta += r.speedDelta;
            if (r.grade == 2) ++cleanCnt;
        }
        const float n = static_cast<float>(recHistory_.size());
        const float avgAng = sumAng / n;
        const float avgDelta = sumDelta / n;

        if (avgAng > 20.0f)
        {
            coachTips_.push_back(CoachTip{
                CoachSeverity::Critical, ActiveModule::BoostRecovery,
                "Spatne rovnani podvozku pri dopadu",
                "Nos nebo kola ti pri kontaktu uhybaji od vektoru rychlosti. Pred dopadem dotoc auto a pri dotyku kratce podrz Powerslide.",
                "Prum. uhel: " + Fmt(avgAng, 0) + " deg",
                1
            });
        }
        else if (avgDelta < -220.0f)
        {
            coachTips_.push_back(CoachTip{
                CoachSeverity::Warn, ActiveModule::BoostRecovery,
                "Ztratis rychlost po dopadu",
                "Uhel uz mas solidni, ale brzdi te kontakt. Zkus nacasovat wavedash hned pri dopadu prvnich kol.",
                "Prum. delta: " + Fmt(avgDelta, 0) + " uu/s",
                1
            });
        }
        else if (cleanCnt * 100 >= static_cast<int>(recHistory_.size()) * 70)
        {
            coachTips_.push_back(CoachTip{
                CoachSeverity::Good, ActiveModule::BoostRecovery,
                "Ciste recoveries!",
                "Udrzujes rychlost i uhel. Zkus zapnout Chaos Bump s kratsim intervalem nebo Low-Boost cap na 36.",
                "Clean: " + std::to_string(cleanCnt) + "/" + std::to_string(recHistory_.size()),
                1
            });
        }
    }

    if (ftHistory_.size() >= 4)
    {
        float sumRel = 0.f, sumDist = 0.f, sumPow = 0.f;
        int ctrlCnt = 0, powCnt = 0, t2Sum = 0, t2Cnt = 0;
        for (const auto& f : ftHistory_)
        {
            if (f.isPower) { sumPow += f.exitK
