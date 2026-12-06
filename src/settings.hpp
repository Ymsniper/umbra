#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Menu settings, saved to settings.cfg on exit and reloaded at
// launch. Game offsets are separate and live in offsets.cfg.
#include "global.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unistd.h>

// Menu settings that survive a restart.

// run.sh starts the binary from build/, so a bare "settings.cfg" resolves to
// build/settings.cfg and the file kept with the project is never read. Resolve
// once, searching the working directory and then the parent, exactly as the
// offsets loader does, and use the same path for saving so the two do not
// diverge into separate files.
inline const std::string& settingsPath() {
    static std::string resolved;
    if (!resolved.empty()) return resolved;
    auto exists = [](const char* p) { std::ifstream f(p); return (bool)f; };
    if      (exists("settings.cfg"))     resolved = "settings.cfg";
    else if (exists("../settings.cfg"))  resolved = "../settings.cfg";
    // Neither exists yet: if we are running from build/, the project directory
    // above is where it belongs, not beside the binary.
    else if (exists("../CMakeLists.txt")) resolved = "../settings.cfg";
    else                                  resolved = "settings.cfg";
    return resolved;
}

inline const char* kSettingsFile = "settings.cfg";

struct SettingRef {
    enum Kind { BOOL, INT, FLOAT } kind;
    void* p;
};

inline std::map<std::string, SettingRef> settingFields() {
    return {
        {"esp_boxes",      {SettingRef::BOOL,  &g_espBoxes}},
        {"esp_snaplines",  {SettingRef::BOOL,  &g_espSnaplines}},
        {"esp_snap_center",{SettingRef::BOOL,  &g_espSnapCenter}},
        {"esp_health",     {SettingRef::BOOL,  &g_espHealth}},
        {"esp_name",       {SettingRef::BOOL,  &g_espName}},
        {"esp_distance",   {SettingRef::BOOL,  &g_espDistance}},
        {"esp_teamcolor",  {SettingRef::BOOL,  &g_espTeamColor}},
        {"esp_teammates",  {SettingRef::BOOL,  &g_espTeammates}},
        {"esp_self",       {SettingRef::BOOL,  &g_espSelf}},
        {"esp_spectators", {SettingRef::BOOL,  &g_espSpectators}},
        {"esp_alpha",      {SettingRef::INT,   &g_espAlpha}},
        {"esp_thickness",  {SettingRef::FLOAT, &g_espThickness}},
        {"esp_text_size",  {SettingRef::FLOAT, &g_espTextSize}},
        {"box_min_px",     {SettingRef::FLOAT, &g_boxMinPx}},
        {"box_headroom",   {SettingRef::FLOAT, &g_boxHeadroom}},
        {"max_esp_dist",   {SettingRef::FLOAT, &g_maxEspDist}},
        {"fov_scale",      {SettingRef::FLOAT, &g_fovScale}},
        {"fov",            {SettingRef::FLOAT, &g_fov}},
        {"aim_enabled",    {SettingRef::BOOL,  &g_aimEnabled}},
        {"aim_button",     {SettingRef::INT,   &g_aimButton}},
        {"aim_bone",       {SettingRef::INT,   &g_aimBone}},
        {"aim_zone",       {SettingRef::BOOL,  &g_aimZone}},
        {"aim_zone_depth", {SettingRef::FLOAT, &g_aimZoneDepth}},
        {"aim_legs",       {SettingRef::BOOL,  &g_aimLegs}},
        {"esp_skeleton",   {SettingRef::BOOL,  &g_espSkeleton}},
        {"esp_prop_skeleton", {SettingRef::BOOL, &g_espPropSkeleton}},
        {"esp_outline",       {SettingRef::BOOL,  &g_espOutline}},
        {"esp_outline_width", {SettingRef::FLOAT, &g_espOutlineWidth}},
        {"esp_outline_fill",  {SettingRef::INT,   &g_espOutlineFill}},
        {"aim_smooth",     {SettingRef::FLOAT, &g_aimSmooth}},
        {"aim_fov_px",     {SettingRef::FLOAT, &g_aimFovPx}},
        {"aim_max_dist",   {SettingRef::FLOAT, &g_aimMaxDist}},
        {"aim_ignore_spectators", {SettingRef::BOOL, &g_aimIgnoreSpectators}},
        {"aim_head_lift",  {SettingRef::FLOAT, &g_aimHeadLift}},
        {"aim_target_bias",{SettingRef::FLOAT, &g_aimTargetBias}},
        {"aim_weak_bias",  {SettingRef::FLOAT, &g_aimWeakBias}},
        {"aim_sticky",     {SettingRef::BOOL,  &g_aimSticky}},
        {"aim_stickiness", {SettingRef::FLOAT, &g_aimStickiness}},
        {"aim_dist_fov",   {SettingRef::BOOL,  &g_aimDistFov}},
        {"aim_show_fov",   {SettingRef::BOOL,  &g_aimShowFov}},
        {"aim_smooth_mode",{SettingRef::INT,   &g_aimSmoothMode}},
        {"aim_inertia",    {SettingRef::FLOAT, &g_aimInertia}},
        {"aim_head_fwd",   {SettingRef::FLOAT, &g_aimHeadFwd}},
        {"aim_head_up",    {SettingRef::FLOAT, &g_aimHeadUp}},
        {"trig_enabled",   {SettingRef::BOOL,  &g_trigEnabled}},
        {"trig_button",    {SettingRef::INT,   &g_trigButton}},
        {"trig_forgive",   {SettingRef::FLOAT, &g_trigForgiveness}},
        {"trig_activate_ms",{SettingRef::INT,  &g_trigActivateMs}},
        {"trig_delay_ms",  {SettingRef::INT,   &g_trigDelayMs}},
        {"trig_hold_ms",   {SettingRef::INT,   &g_trigHoldMs}},
        {"trig_cooldown",  {SettingRef::INT,   &g_trigCooldownMs}},
        {"rapid_enabled",  {SettingRef::BOOL,  &g_rapidEnabled}},
        {"rapid_button",   {SettingRef::INT,   &g_rapidButton}},
        {"rapid_rate",     {SettingRef::FLOAT, &g_rapidRate}},
        {"rapid_start",    {SettingRef::BOOL,  &g_rapidStart}},
        {"rapid_start_ms", {SettingRef::INT,   &g_rapidStartMs}},
        {"rapid_delay_from_ms", {SettingRef::INT, &g_rapidDelayFrom}},
        {"rapid_delay_to_ms",   {SettingRef::INT, &g_rapidDelayTo}},
        {"rapid_aim_rest",        {SettingRef::BOOL, &g_rapidAimRest}},
        {"rapid_rest_from_ms",    {SettingRef::INT,  &g_rapidRestOffFrom}},
        {"rapid_rest_to_ms",      {SettingRef::INT,  &g_rapidRestOffTo}},
        {"rapid_resume_ms",       {SettingRef::INT,  &g_rapidRestLeadMs}},
        {"rapid_resume_from_ms",  {SettingRef::INT,  &g_rapidRestLeadFrom}},
        {"rapid_resume_to_ms",    {SettingRef::INT,  &g_rapidRestLeadTo}},
        {"rapid_main_only",       {SettingRef::BOOL, &g_rapidMainOnly}},
        {"trig_skeleton",  {SettingRef::BOOL,  &g_trigSkeleton}},
        {"trig_skel_part", {SettingRef::INT,   &g_trigSkelPart}},
        {"trig_size_scale",{SettingRef::FLOAT, &g_trigSizeScale}},
        {"trig_min_tol",   {SettingRef::FLOAT, &g_trigMinTol}},
        {"trig_mesh",      {SettingRef::BOOL,  &g_trigMesh}},
        {"aim_predict",    {SettingRef::BOOL,  &g_aimPredict}},
        {"aim_lead_ms",    {SettingRef::FLOAT, &g_aimLeadMs}},
        {"aim_shot_speed", {SettingRef::FLOAT, &g_aimShotSpeed}},
        {"aim_curve",      {SettingRef::BOOL,  &g_aimCurve}},
        {"aim_curve_x",    {SettingRef::FLOAT, &g_aimCurveX}},
        {"aim_curve_y",    {SettingRef::FLOAT, &g_aimCurveY}},
        {"aim_curve_above",{SettingRef::BOOL,  &g_aimCurveAbove}},
        {"aim_curve_random",{SettingRef::BOOL, &g_aimCurveRandom}},
        {"aim_curve_jitter",{SettingRef::FLOAT,&g_aimCurveJitter}},
        {"aim_noise",      {SettingRef::BOOL,  &g_aimNoise}},
        {"aim_noise_amt",  {SettingRef::FLOAT, &g_aimNoiseAmt}},
        {"aim_reach",      {SettingRef::BOOL,  &g_aimReach}},
        {"aim_quickscope", {SettingRef::BOOL,  &g_aimQuickScope}},
        {"aim_quick_restore_ms", {SettingRef::INT, &g_aimQuickRestoreMs}},
        {"aim_kill_pause",       {SettingRef::BOOL, &g_aimKillPause}},
        {"aim_kill_restore_ms",  {SettingRef::INT,  &g_aimKillRestoreMs}},
        {"aim_lost_wait",        {SettingRef::BOOL, &g_aimLostWait}},
        {"aim_lost_wait_ms",     {SettingRef::INT,  &g_aimLostWaitMs}},
        {"aim_main_only",        {SettingRef::BOOL, &g_aimMainOnly}},
        {"aim_visible_only",  {SettingRef::BOOL, &g_aimVisibleOnly}},
        {"trig_visible_only", {SettingRef::BOOL, &g_trigVisibleOnly}},
        {"vis_style",         {SettingRef::INT,  &g_visStyle}},
        {"vis_dim_alpha",     {SettingRef::INT,  &g_visDimAlpha}},
        {"vis_x_thick",       {SettingRef::FLOAT,&g_visXThick}},
        {"vis_tolerance",     {SettingRef::FLOAT,&g_visTolerance}},
        {"vis_physx",         {SettingRef::BOOL, &g_visPhysX}},
        {"sonar_enabled",  {SettingRef::BOOL,  &g_sonarEnabled}},
        {"sonar_range",    {SettingRef::FLOAT, &g_sonarRange}},
        {"sonar_alpha",    {SettingRef::INT,   &g_sonarAlpha}},
        {"sonar_letters",  {SettingRef::BOOL,  &g_sonarLetters}},
        {"sonar_rings",    {SettingRef::BOOL,  &g_sonarRings}},
        {"sonar_lock",     {SettingRef::BOOL,  &g_sonarLock}},
        {"sonar_x",        {SettingRef::FLOAT, &g_sonarX}},
        {"sonar_y",        {SettingRef::FLOAT, &g_sonarY}},
        {"sonar_w",        {SettingRef::FLOAT, &g_sonarW}},
        {"sonar_h",        {SettingRef::FLOAT, &g_sonarH}},
        {"oof_enabled",      {SettingRef::BOOL,  &g_oofEnabled}},
        {"oof_radius",       {SettingRef::FLOAT, &g_oofRadius}},
        {"oof_size",         {SettingRef::FLOAT, &g_oofSize}},
        {"oof_max_dist",     {SettingRef::FLOAT, &g_oofMaxDist}},
        {"oof_scale_dist",   {SettingRef::BOOL,  &g_oofScaleDist}},
        {"oof_alpha",        {SettingRef::INT,   &g_oofAlpha}},
        {"oof_far_alpha",    {SettingRef::INT,   &g_oofFarAlpha}},
        {"oof_letters",      {SettingRef::BOOL,  &g_oofLetters}},
        {"oof_distance",     {SettingRef::BOOL,  &g_oofDistance}},
        {"oof_height",       {SettingRef::BOOL,  &g_oofHeight}},
        {"oof_height_m",     {SettingRef::FLOAT, &g_oofHeightM}},
        {"oof_health",       {SettingRef::BOOL,  &g_oofHealth}},
        {"oof_teammates",    {SettingRef::BOOL,  &g_oofTeammates}},
        {"oof_flash",        {SettingRef::BOOL,  &g_oofFlash}},
        {"oof_flash_dist",   {SettingRef::FLOAT, &g_oofFlashDist}},
        {"oof_flash_min_hz", {SettingRef::FLOAT, &g_oofFlashMinHz}},
        {"oof_flash_max_hz", {SettingRef::FLOAT, &g_oofFlashMaxHz}},
        {"menu_alpha",     {SettingRef::INT,   &g_menuAlpha}},
        {"menu_w",         {SettingRef::FLOAT, &g_menuW}},
        {"menu_h",         {SettingRef::FLOAT, &g_menuH}},
    };
}

inline bool loadSettings(const char* path = nullptr) {
    if (!path) path = settingsPath().c_str();
    std::ifstream f(path);
    if (!f) return false;
    auto fields = settingFields();
    std::string line;
    int n = 0;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && isspace((unsigned char)k.back()))  k.pop_back();
        while (!v.empty() && isspace((unsigned char)v.front())) v.erase(v.begin());
        auto it = fields.find(k);
        if (it == fields.end()) continue;
        switch (it->second.kind) {
            case SettingRef::BOOL:  *(bool*) it->second.p = (atoi(v.c_str()) != 0); break;
            case SettingRef::INT:   *(int*)  it->second.p = atoi(v.c_str());        break;
            case SettingRef::FLOAT: *(float*)it->second.p = (float)atof(v.c_str()); break;
        }
        n++;
    }
    // A settings file from a build that had a third aiming mode, the human
    // hand, can still ask for it; inertia is the nearest of the two left.
    if (g_aimSmoothMode < 0 || g_aimSmoothMode > 1) g_aimSmoothMode = 1;
    if (g_aimBone < 0 || g_aimBone > 4) g_aimBone = 1;
    g_aimZoneDepth = std::clamp(g_aimZoneDepth, 0.f, 0.9f);
    g_rapidRate    = std::clamp(g_rapidRate, 1.f, 30.f);
    if (g_rapidButton < 0 || g_rapidButton > 2) g_rapidButton = 0;
    g_rapidStartMs   = std::clamp(g_rapidStartMs, 0, 5000);
    g_rapidDelayFrom = std::clamp(g_rapidDelayFrom, -1000, 1000);
    g_rapidDelayTo   = std::clamp(g_rapidDelayTo, -1000, 1000);
    g_rapidRestOffFrom  = std::clamp(g_rapidRestOffFrom, -1000, 1000);
    g_rapidRestOffTo    = std::clamp(g_rapidRestOffTo, -1000, 1000);
    g_rapidRestLeadMs   = std::clamp(g_rapidRestLeadMs, 0, 1000);
    g_rapidRestLeadFrom = std::clamp(g_rapidRestLeadFrom, -1000, 1000);
    g_rapidRestLeadTo   = std::clamp(g_rapidRestLeadTo, -1000, 1000);
    printf("[settings] loaded %d value(s) from %s\n", n, path);
    return n > 0;
}

// Everything the settings are worth, as one number. Cheap enough to take every
// frame, which is what says whether anything needs writing.
inline uint64_t settingsFingerprint() {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* p, size_t n) {
        const unsigned char* b = (const unsigned char*)p;
        for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    };
    for (auto& kv : settingFields()) {
        switch (kv.second.kind) {
            case SettingRef::BOOL:  { const int v = *(bool*)kv.second.p ? 1 : 0; mix(&v, sizeof v); break; }
            case SettingRef::INT:   mix(kv.second.p, sizeof(int));   break;
            case SettingRef::FLOAT: mix(kv.second.p, sizeof(float)); break;
        }
    }
    return h;
}

// Written beside the file and renamed over it. A plain write truncates first,
// so a tool killed mid-write leaves nothing at all, which is worse than
// leaving yesterday's settings. The previous contents are kept once, so a
// session that went wrong can be undone by hand.
inline bool saveSettings(const char* path = nullptr) {
    const std::string target = path ? std::string(path) : settingsPath();
    const std::string tmp    = target + ".new";
    FILE* fp = fopen(tmp.c_str(), "w");
    if (!fp) return false;
    {
        std::ifstream prev(target, std::ios::binary);
        if (prev) {
            std::ofstream bak(target + ".bak", std::ios::binary);
            bak << prev.rdbuf();
        }
    }
    std::ostringstream f;
    f << "# TheFinals menu settings. Delete this file to go back to defaults.\n";
    for (auto& kv : settingFields()) {
        char buf[128];
        switch (kv.second.kind) {
            case SettingRef::BOOL:
                snprintf(buf, sizeof(buf), "%-16s = %d\n", kv.first.c_str(),
                         *(bool*)kv.second.p ? 1 : 0); break;
            case SettingRef::INT:
                snprintf(buf, sizeof(buf), "%-16s = %d\n", kv.first.c_str(),
                         *(int*)kv.second.p); break;
            case SettingRef::FLOAT:
                snprintf(buf, sizeof(buf), "%-16s = %.3f\n", kv.first.c_str(),
                         *(float*)kv.second.p); break;
        }
        f << buf;
    }
    const std::string out = f.str();
    const bool ok = fwrite(out.data(), 1, out.size(), fp) == out.size();
    fflush(fp);
    fsync(fileno(fp));
    fclose(fp);
    if (!ok) { ::remove(tmp.c_str()); return false; }
    if (::rename(tmp.c_str(), target.c_str()) != 0) { ::remove(tmp.c_str()); return false; }
    return true;
}
