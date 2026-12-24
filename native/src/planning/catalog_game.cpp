// Domain: target-catalog
// 体験の目標: ゲーム (通信対戦を含む)。spec/data/experience-goal-catalog.md の写し
// (src/catalog/game.ts と同じ中身)
#include "planning/catalog.hpp"

namespace augur::planning {

const std::vector<CatalogEntry>& game_entries() {
    static const std::vector<CatalogEntry> entries{
        {.id = "EG-G01",
         .quality = "control_latency",
         .domain = "game",
         .feel = "the character moves the instant I press, controls feel tight",
         .objective = "Input becomes visible action within frames, not within perceptible delay.",
         .key_results =
             {
                 {"KR-G01a",
                  {.metric = "input_to_display",
                   .threshold = 50,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "about 3 frames at 60fps, core actions in local play"},
                 {"KR-G01b",
                  {.metric = "input_drop_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "inputs within the buffer window are never lost"},
             },
         .patterns =
             {
                 {"TP-G01-1",
                  "performance",
                  "Input-to-photon measurement",
                  "Given an instrumented build with input and present timestamps, when a scripted "
                  "core action fires, then the measured input-to-display latency must be within "
                  "the budget.",
                  {"KR-G01a"}},
                 {"TP-G01-2",
                  "integration",
                  "Input buffer integrity",
                  "Given a scripted input sequence at frame boundaries and under induced frame "
                  "spikes, when the sequence completes, then every buffered input must have "
                  "registered exactly once.",
                  {"KR-G01b"}},
             },
         .typical_exemptions = {"menus and inventory screens", "cutscenes", "turn-based phases"}},
        {.id = "EG-G02",
         .quality = "frame_pacing",
         .domain = "game",
         .feel = "no hitches mid-fight, no stutter when a new area loads",
         .objective =
             "Frame delivery stays even under gameplay load; the worst frames stay invisible.",
         .key_results =
             {
                 {"KR-G02a",
                  {.metric = "frame_time",
                   .threshold = 16.7,
                   .unit = "ms",
                   .percentile = 99,
                   .scope = {}},
                  "frame budget during representative gameplay (33.3ms at 30fps)"},
                 {"KR-G02b",
                  {.metric = "hitch_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "frames over 100ms, including asset streaming and shader compilation"},
             },
         .patterns =
             {
                 {"TP-G02-1",
                  "performance",
                  "Gameplay trace guardrail",
                  "Given a recorded gameplay segment replayed on an instrumented build, when the "
                  "frame trace is analyzed, then p99 frame time and hitch count must stay within "
                  "budget.",
                  {"KR-G02a", "KR-G02b"}},
                 {"TP-G02-2",
                  "integration",
                  "Streaming hitch audit",
                  "Given a scripted traversal crossing asset-streaming boundaries, when frames are "
                  "traced, then no hitch may exceed the budget.",
                  {"KR-G02b"}},
             },
         .typical_exemptions = {"loading screens with progress display"}},
        {.id = "EG-G03",
         .quality = "netplay_responsiveness",
         .domain = "game",
         .feel = "online feels like offline, my shots register",
         .objective =
             "Networked actions feel locally executed within the supported connection envelope.",
         .key_results =
             {
                 {"KR-G03a",
                  {.metric = "perceived_action_latency",
                   .threshold = 100,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "at the supported RTT ceiling, via prediction and lag compensation"},
                 {"KR-G03b",
                  {.metric = "tick_overrun_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "actions processed within one server tick; tick duration p99 fits the tick "
                  "interval at target load"},
             },
         .patterns =
             {
                 {"TP-G03-1",
                  "e2e",
                  "Emulated-RTT action test",
                  "Given two headless clients connected through network emulation at the supported "
                  "RTT ceiling, when a scripted action fires, then the acting client’s perceived "
                  "action latency must be within the budget.",
                  {"KR-G03a"}},
                 {"TP-G03-2",
                  "performance",
                  "Tick budget guardrail",
                  "Given the server under representative match load, when tick durations are "
                  "measured externally, then p99 tick duration must fit the tick interval.",
                  {"KR-G03b"}},
             },
         .typical_exemptions = {"lobby", "chat", "inventory", "shop"}},
        {.id = "EG-G04",
         .quality = "sync_integrity",
         .domain = "game",
         .feel = "we all see the same game, no rubber-banding, no phantom hits",
         .objective = "All peers agree on the game state, and corrections stay imperceptible.",
         .key_results =
             {
                 {"KR-G04a",
                  {.metric = "desync_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "across a full match, verified by periodic state checksums"},
                 {"KR-G04b",
                  {.metric = "rollback_depth",
                   .threshold = 3,
                   .unit = "frames",
                   .percentile = {},
                   .scope = {}},
                  "at the supported RTT ceiling — corrections stay invisible"},
                 {"KR-G04c",
                  {.metric = "authority_divergence",
                   .threshold = 1,
                   .unit = "units",
                   .percentile = {},
                   .scope = {}},
                  "client prediction vs server authority outside correction windows; adjust per "
                  "game"},
             },
         .patterns =
             {
                 {"TP-G04-1",
                  "regression",
                  "Deterministic replay check",
                  "Given the same input script run on two simulation instances, when state "
                  "checksums are compared every N frames, then all checksums must match.",
                  {"KR-G04a"}},
                 {"TP-G04-2",
                  "integration",
                  "Rollback depth audit",
                  "Given emulated jitter at the supported RTT ceiling, when a scripted exchange "
                  "runs, then no correction may exceed the budgeted rollback depth.",
                  {"KR-G04b"}},
                 {"TP-G04-3",
                  "integration",
                  "Authority divergence guardrail",
                  "Given a scripted movement pattern under emulated latency, when client and "
                  "server positions are sampled, then divergence must stay within the threshold.",
                  {"KR-G04c"}},
             },
         .typical_exemptions = {"spectator/replay views with declared delay"}},
        {.id = "EG-G05",
         .quality = "disruption_tolerance",
         .domain = "game",
         .feel = "a bad connection bends the game, it does not break it",
         .objective = "Real-world network conditions degrade the experience gracefully, never "
                      "catastrophically.",
         .key_results =
             {
                 {"KR-G05a",
                  {.metric = "degradation_failures",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "playable at packet loss ≤ 5% and jitter ≤ 30ms: inputs accepted, state "
                  "advances, no crash or desync"},
                 {"KR-G05b",
                  {.metric = "reconnect_to_match",
                   .threshold = 10000,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "after a transient disconnect, with match state restored"},
                 {"KR-G05c",
                  {.metric = "grace_window_losses",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "no forfeit or progress loss within the declared grace window"},
             },
         .patterns =
             {
                 {"TP-G05-1",
                  "flaky",
                  "Degraded-network soak",
                  "Given a scripted match under emulated loss and jitter at the budget boundary, "
                  "when the match runs to completion N times, then zero runs may crash, desync, or "
                  "become unplayable.",
                  {"KR-G05a"}},
                 {"TP-G05-2",
                  "e2e",
                  "Rejoin flow",
                  "Given a client whose connection is killed mid-match, when it reconnects within "
                  "the grace window, then it rejoins the same match with state restored within the "
                  "budget.",
                  {"KR-G05b", "KR-G05c"}},
             },
         .typical_exemptions = {"sustained outages beyond the declared grace window",
                                "tournament modes with stricter declared rules"}},
        {.id = "EG-G06",
         .quality = "matchmaking_flow",
         .domain = "game",
         .feel = "I get into a match fast, opponents feel about my level",
         .objective = "Getting into a fair match is fast and predictable.",
         .key_results =
             {
                 {"KR-G06a",
                  {.metric = "queue_time",
                   .threshold = 120000,
                   .unit = "ms",
                   .percentile = 90,
                   .scope = {}},
                  "regional budget at the reference player population"},
                 {"KR-G06b",
                  {.metric = "skill_delta",
                   .threshold = 1,
                   .unit = "tier",
                   .percentile = {},
                   .scope = {}},
                  "between matched players for ranked modes"},
                 {"KR-G06c",
                  {.metric = "match_abort_rate",
                   .threshold = 1,
                   .unit = "%",
                   .percentile = {},
                   .scope = {}},
                  "formed matches start instead of dissolving"},
             },
         .patterns =
             {
                 {"TP-G06-1",
                  "integration",
                  "Simulated-pool matchmaking",
                  "Given a synthetic player population with a realistic skill distribution, when "
                  "matchmaking runs, then p90 queue time and per-match skill delta must stay "
                  "within budget.",
                  {"KR-G06a", "KR-G06b"}},
                 {"TP-G06-2",
                  "flaky",
                  "Match formation soak",
                  "Given N matchmaking cycles driven by headless clients, when results are "
                  "tallied, then the abort rate must stay within budget.",
                  {"KR-G06c"}},
             },
         .typical_exemptions = {"off-peak population", "placement matches"}},
        {.id = "EG-G07",
         .quality = "load_seamlessness",
         .domain = "game",
         .feel = "the world just continues, fast travel is fast",
         .objective = "In-game transitions never eject the player from the experience.",
         .key_results =
             {
                 {"KR-G07a",
                  {.metric = "scene_load",
                   .threshold = 5000,
                   .unit = "ms",
                   .percentile = 95,
                   .scope = {}},
                  "area transitions and fast travel"},
                 {"KR-G07b",
                  {.metric = "input_lockout",
                   .threshold = 200,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "during masked transitions — the game acknowledges input while loading"},
                 {"KR-G07c",
                  {.metric = "visible_pop_in_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "within the declared tolerance during in-world streaming"},
             },
         .patterns =
             {
                 {"TP-G07-1",
                  "performance",
                  "Transition timing sweep",
                  "Given every major transition scripted (area changes, fast travel, respawn), "
                  "when load times are measured externally, then p95 must stay within budget.",
                  {"KR-G07a"}},
                 {"TP-G07-2",
                  "e2e",
                  "Masked-transition input check",
                  "Given inputs sent during a masked transition, when the transition completes, "
                  "then each input must have been acknowledged within the lockout budget.",
                  {"KR-G07b"}},
             },
         .typical_exemptions = {"initial boot (startup_readiness)", "platform-mandated screens"}},
        {.id = "EG-G08",
         .quality = "audio_visual_sync",
         .domain = "game",
         .feel = "hits sound when they land, no lip-sync drift",
         .objective = "What the player hears matches what they see, frame-close.",
         .key_results =
             {
                 {"KR-G08a",
                  {.metric = "av_offset",
                   .threshold = 45,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "between a visual event and its sound"},
                 {"KR-G08b",
                  {.metric = "audio_dropout_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "during representative gameplay"},
                 {"KR-G08c",
                  {.metric = "input_to_audio",
                   .threshold = 50,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "rhythm/timing-critical modes: fits the declared judgment window"},
             },
         .patterns =
             {
                 {"TP-G08-1",
                  "integration",
                  "Event-sync capture",
                  "Given an instrumented build emitting timestamps for impact frames and sound "
                  "onsets, when N scripted events fire, then every offset must stay within budget.",
                  {"KR-G08a"}},
                 {"TP-G08-2",
                  "flaky",
                  "Dropout soak",
                  "Given full-session audio captured during scripted gameplay, when analyzed, then "
                  "zero dropouts or glitches may appear.",
                  {"KR-G08b"}},
             },
         .typical_exemptions = {"designed audio delay (distance attenuation, echo)"}},
        {.id = "EG-G09",
         .quality = "fairness_feel",
         .domain = "game",
         .feel = "I died because I was outplayed, not because of the network",
         .objective = "Network conditions and implementation details never grant one player an "
                      "unearned edge.",
         .key_results =
             {
                 {"KR-G09a",
                  {.metric = "hit_registration_disagreement",
                   .threshold = 5,
                   .unit = "%",
                   .percentile = {},
                   .scope = {}},
                  "client-perceived hits confirmed by the server within tolerance, symmetric "
                  "across players"},
                 {"KR-G09b",
                  {.metric = "peeker_advantage",
                   .threshold = 100,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "at the supported RTT asymmetry"},
                 {"KR-G09c",
                  {.metric = "client_only_trust_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "every gameplay-critical action validated server-side"},
             },
         .patterns =
             {
                 {"TP-G09-1",
                  "integration",
                  "Asymmetric-RTT duel",
                  "Given two scripted clients under asymmetric emulated latency, when standard "
                  "duels run in both directions, then hit agreement and peeker advantage must stay "
                  "within budget for both sides.",
                  {"KR-G09a", "KR-G09b"}},
                 {"TP-G09-2",
                  "contract",
                  "Authority contract",
                  "Given all gameplay-critical actions enumerated, when server handling is "
                  "checked, then each must have server-side validation.",
                  {"KR-G09c"}},
                 {"TP-G09-3",
                  "security",
                  "Out-of-envelope rejection",
                  "Given a modified client submitting impossible movement or actions, when the "
                  "server processes them, then it must reject them and keep shared state "
                  "consistent.",
                  {"KR-G09c"}},
             },
         .typical_exemptions = {"casual/custom modes with declared rules"}},
        {.id = "EG-G10",
         .quality = "progression_integrity",
         .domain = "game",
         .feel = "my save is sacred, a crash costs me minutes, not hours",
         .objective = "Player progress survives crashes, power loss, and sync conflicts.",
         .key_results =
             {
                 {"KR-G10a",
                  {.metric = "corrupted_save_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "interrupting a save never corrupts; the last good save always loads"},
                 {"KR-G10b",
                  {.metric = "progress_loss_after_crash",
                   .threshold = 300000,
                   .unit = "ms",
                   .percentile = {},
                   .scope = {}},
                  "within the declared autosave interval (default 5 minutes)"},
                 {"KR-G10c",
                  {.metric = "sync_policy_violations",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "cloud conflicts resolve by the declared policy, never silently discarding newer "
                  "progress"},
             },
         .patterns =
             {
                 {"TP-G10-1",
                  "integration",
                  "Kill-during-save",
                  "Given the process terminated mid-save repeatedly at randomized offsets, when "
                  "the game relaunches, then a valid save must load every time.",
                  {"KR-G10a"}},
                 {"TP-G10-2",
                  "e2e",
                  "Crash loss bound",
                  "Given scripted play followed by a forced crash, when the game relaunches, then "
                  "lost progress must fit within the autosave window.",
                  {"KR-G10b"}},
                 {"TP-G10-3",
                  "integration",
                  "Conflict matrix",
                  "Given constructed divergent local and cloud saves for each conflict class, when "
                  "sync runs, then resolution must follow the declared policy in every case.",
                  {"KR-G10c"}},
             },
         .typical_exemptions = {"hardcore/permadeath modes"}},
        {.id = "EG-G11",
         .quality = "visual_fidelity",
         .domain = "game",
         .feel =
             "the game looks the way it should — no missing textures, no flicker, no broken HUD",
         .objective = "Rendered output stays visually correct across changes, verified from "
                      "captured frames rather than eyeballs.",
         .key_results =
             {
                 {"KR-G11a",
                  {.metric = "golden_image_diff",
                   .threshold = 2,
                   .unit = "%",
                   .percentile = {},
                   .scope = {}},
                  "perceptual difference against approved reference captures, per curated shot"},
                 {"KR-G11b",
                  {.metric = "render_artifact_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "placeholder textures, z-fighting flicker, NaN-colored pixels, full-screen "
                  "corruption in captured segments"},
                 {"KR-G11c",
                  {.metric = "hud_legibility_failures",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "declared HUD and subtitle elements present and legible at every supported "
                  "resolution and aspect ratio"},
             },
         .patterns =
             {
                 {"TP-G11-1",
                  "regression",
                  "Golden-image sweep",
                  "Given a scripted camera tour re-rendered on the candidate build, when each "
                  "capture is compared perceptually against its approved golden reference, then no "
                  "shot may diff beyond the budget without an explicit baseline update.",
                  {"KR-G11a"}},
                 {"TP-G11-2",
                  "integration",
                  "Artifact detector pass",
                  "Given video recorded from scripted gameplay segments, when every frame runs "
                  "through the artifact detectors (placeholder-texture palette, flicker, "
                  "NaN-color), then zero artifacts may be reported.",
                  {"KR-G11b"}},
                 {"TP-G11-3",
                  "e2e",
                  "HUD legibility scan",
                  "Given screenshots captured at each supported resolution and aspect ratio, when "
                  "declared HUD elements are located and text is OCR-verified, then every element "
                  "must be present and legible.",
                  {"KR-G11c"}},
             },
         .typical_exemptions = {"photo mode with user-applied filters",
                                "declared stochastic VFX regions", "loading screens"}},
        {.id = "EG-G12",
         .quality = "content_rating_compliance",
         .domain = "game",
         .feel = "the game never shows more than its rating promised — violence, blood, and gore "
                 "stay within the declared tier",
         .objective = "Captured frames never exceed the declared content rating tier (CERO, ESRB, "
                      "PEGI, IARC) for any descriptor.",
         .key_results =
             {
                 {"KR-G12a",
                  {.metric = "rating_violation_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "frames classified above the declared tier for any descriptor (violence, blood, "
                  "sexual content, language), confirmed by human review"},
                 {"KR-G12b",
                  {.metric = "prohibited_expression_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "expressions the rating body bans outright at every tier, e.g. CERO "
                  "prohibited-expression clauses"},
                 {"KR-G12c",
                  {.metric = "regional_variant_mismatch_count",
                   .threshold = 0,
                   .unit = "count",
                   .percentile = {},
                   .scope = {}},
                  "regional SKU expression settings (blood color, gore toggle) visibly applied in "
                  "captured output"},
             },
         .patterns =
             {
                 {"TP-G12-1",
                  "e2e",
                  "Rated-content frame audit",
                  "Given video captured from scripted playthrough segments covering every "
                  "rating-relevant scene, when each frame is classified against the declared "
                  "descriptor limits, then zero frames may exceed the declared rating tier.",
                  {"KR-G12a", "KR-G12b"}},
                 {"TP-G12-2",
                  "regression",
                  "Flagged-scene rating regression",
                  "Given the corpus of previously flagged scenes, when each scene is re-captured "
                  "and re-classified after a content change, then no classification may exceed its "
                  "accepted baseline.",
                  {"KR-G12a"}},
                 {"TP-G12-3",
                  "integration",
                  "Regional variant capture check",
                  "Given each regional build variant, when identical scenes are captured on every "
                  "variant, then each variant-specific expression setting must be visibly applied "
                  "in its output.",
                  {"KR-G12c"}},
             },
         .typical_exemptions = {"internal debug builds never shipped",
                                "platform-managed overlays outside the rendered output"}},
    };
    return entries;
}

} // namespace augur::planning
