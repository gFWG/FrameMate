#pragma once

#include "core/HistoryStore.h"
#include "cloud/CloudModelSpec.h"

#include <chrono>
#include <functional>

namespace myasr::core {

using TimePoint = std::chrono::steady_clock::time_point;
using Clock = std::function<TimePoint()>;
inline constexpr auto drainInterval = std::chrono::seconds(2);

enum class Phase { Paused, Waiting, Preparing, Starting, Running, Draining, Exiting };
enum class Owner { Endpoint, Processor, Route };
enum class WaitReason { None, Settings, Releases, Endpoint, Network, Model, Credentials, Configuration, Stream, MediaFoundation, AccountQuota, Proxy, Certificate, CloudRetryExhausted };
constexpr bool requiresCloudRepair(WaitReason reason) {
    return reason == WaitReason::Credentials || reason == WaitReason::Configuration ||
           reason == WaitReason::AccountQuota || reason == WaitReason::Proxy || reason == WaitReason::Certificate;
}
enum class KeyEdit { Keep, Set, Clear };
enum class SampleEncoding { SignedPcm, UnsignedPcm, Float };
struct EndpointFormat {
    EndpointEpoch epoch;
    std::uint32_t sampleRate;
    std::uint16_t channels;
    SampleEncoding encoding;
    std::uint16_t containerBits, validBits;
    std::uint32_t channelMask;
    std::uint16_t blockAlign;
};
struct Geometry {
    std::string screenName;
    double leftDip, bottomGapDip, widthDip;
};
struct DisplaySettings {
    std::size_t historyLimit = HistoryStore::defaultLimit;
    std::vector<std::string> fontFamilies{"Yu Gothic UI","Meiryo","Segoe UI"};
    double fontSizePt = 20, secondaryFontSizePt = 14, lookupFontSizePt = 12;
    int fontWeight = 600;
    double letterSpacing = 0, outlineWidth = 0;
    bool shadow = true, lookupUnderline = true;
    std::string foreground = "#FFF4EC", background = "#201C20";
    std::string outlineColor;  // Empty keeps automatic contrast.
    double backgroundOpacity = 0.92;
    std::string theme = "system";
    std::optional<Geometry> geometry;
};
struct SegmentationSettings {
    bool vadEnabled = true;
    int endSilenceMs = 300, fixedWindowMs = 6000;
};
struct SettingsView {
    Route route = Route::Local;
    std::string language = "ja", localModel = "base-q5_1";
    std::string fileModel{cloud::defaultModel(Route::CloudFile)}, realtimeModel{cloud::defaultModel(Route::CloudRealtime)};

    SegmentationSettings localSegmentation, cloudFileSegmentation, cloudRealtimeSegmentation;
    DisplaySettings display;
    std::optional<std::string> dictionaryPath;
};
struct SessionSettings : SettingsView { std::string cloudKey; };
struct RecognitionTarget { Route route; std::string language, model; };
struct Segmentation {
    bool vadEnabled;
    int intervalMs;
    bool operator==(const Segmentation&) const = default;
};
struct SettingsLoaded { SessionSettings saved; };
struct SettingsCommitted {
    std::uint64_t id, revision;
    SessionSettings saved;
    KeyEdit keyEdit = KeyEdit::Keep;
    std::optional<DictVersion> dictionary{};
};
struct DictionaryPublished { DictVersion version; };
struct SettingsFailed { std::uint64_t id; std::string fieldOrError; };
struct ClearCredential { std::uint64_t id; };
struct Visibility { bool visible; };
struct DesktopAvailable { bool available; };
struct Sleep {};
struct Resume {};
struct Exit {};
struct EndpointReady { RunKey run; EndpointFormat format; std::string friendlyName{}; };
struct ProcessorReady { RunKey run; };
struct RouteReady { RunKey run; std::optional<TimePoint> received{}; };
struct Started { RunKey run; };
struct Released { RunKey run; Owner owner; };
// A route can lose real input before a turn exists. Keep its observed, disjoint spans
// with the owning generation's receipt, including normal connection rotation.
struct InputLoss { GapReason reason; std::vector<SourceSpan> observed; };
struct UnassignedInput { RunKey run; InputLoss loss; };
struct Failed { RunKey run; WaitReason reason; std::optional<TimePoint> retryAfter{}; std::optional<InputLoss> inputLoss{}; std::optional<TimePoint> received{}; };
struct RetryDue { std::uint64_t session, token; };
struct RetryRecognition {};
struct ConditionChanged { WaitReason reason; std::string model{}; };
struct Navigate { HistoryDirection direction; };
struct SelectHistory { HistoryId id; };
struct ReturnToLive {};
using SessionInput = std::variant<SettingsLoaded,SettingsCommitted,SettingsFailed,ClearCredential,
    Visibility,DesktopAvailable,Sleep,Resume,Exit,EndpointReady,ProcessorReady,RouteReady,Started,
    Released,Failed,UnassignedInput,RetryDue,RetryRecognition,ConditionChanged,Navigate,SelectHistory,ReturnToLive,Annotated,DictionaryPublished>;

struct PrepareEndpoint { RunKey run; };
struct PrepareProcessor { RunKey run; EndpointFormat format; Segmentation segmentation; Route route; std::string language; };
struct PrepareRoute { RunKey run; Route route; std::string model, language, cloudKey; };
struct StartCapture { RunKey run; };
struct CutAndDrain { RunKey run; TimePoint deadline; };
struct CancelRun { RunKey run; };
struct InferenceStarted { TurnKey turn; TimePoint started, deadline; };
struct ScheduleRetry { std::uint64_t session, token; TimePoint due; };
struct CancelRetry { std::uint64_t token; };
struct CheckDesktop {};
struct AnnotateEntries { std::vector<HistoryId> ids; };
struct SaveSettled { std::uint64_t id, revision; };
struct SaveError { std::uint64_t id; std::string fieldOrError; bool clearMayRemainOnDisk; };
struct ReportGap { RunKey run; GapReason reason; std::optional<FileSizeIssue> fileSize{}; std::optional<SourceSpan> sourceSpan{}; };
using Effect = std::variant<PrepareEndpoint,PrepareProcessor,PrepareRoute,StartCapture,CutAndDrain,
    CancelRun,InferenceStarted,ScheduleRetry,CancelRetry,CheckDesktop,AnnotateEntries,SaveSettled,SaveError,ReportGap>;
using Effects = std::vector<Effect>;

}  // namespace myasr::core
