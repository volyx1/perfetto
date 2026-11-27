/*
 * Copyright (C) 2024 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "src/trace_processor/importers/android_bugreport/android_dumpstate_event_parser.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "perfetto/base/logging.h"
#include "perfetto/base/status.h"
#include "perfetto/ext/base/fnv_hash.h"
#include "perfetto/ext/base/murmur_hash.h"
#include "perfetto/ext/base/no_destructor.h"
#include "perfetto/ext/base/status_macros.h"
#include "perfetto/ext/base/status_or.h"
#include "perfetto/ext/base/string_utils.h"
#include "perfetto/ext/base/string_view.h"
#include "perfetto/ext/base/string_view_splitter.h"
#include "perfetto/ext/base/utils.h"
#include "src/trace_processor/importers/android_bugreport/android_battery_stats_history_string_tracker.h"
#include "src/trace_processor/importers/android_bugreport/android_dumpstate_event.h"
#include "src/trace_processor/importers/common/event_tracker.h"
#include "src/trace_processor/importers/common/slice_tracker.h"
#include "src/trace_processor/importers/common/track_compressor.h"
#include "src/trace_processor/importers/common/track_tracker.h"
#include "src/trace_processor/importers/common/tracks.h"
#include "src/trace_processor/importers/common/tracks_common.h"
#include "src/trace_processor/importers/common/tracks_internal.h"
#include "src/trace_processor/storage/trace_storage.h"
#include "src/trace_processor/types/trace_processor_context.h"

namespace perfetto::trace_processor {

namespace {
base::StatusOr<std::string> GetEventFromShortName(base::StringView short_name) {
  static const base::NoDestructor<std::unordered_map<
      base::StringView, std::string, base::MurmurHash<base::StringView>>>
      checkin_event_name_to_enum(
          std::unordered_map<base::StringView, std::string,
                             base::MurmurHash<base::StringView>>({
              {"Enl", "null"},       {"Epr", "proc"},
              {"Efg", "fg"},         {"Etp", "top"},
              {"Esy", "sync"},       {"Ewl", "wake_lock_in"},
              {"Ejb", "job"},        {"Eur", "user"},
              {"Euf", "userfg"},     {"Ecn", "conn"},
              {"Eac", "active"},     {"Epi", "pkginst"},
              {"Epu", "pkgunin"},    {"Eal", "alarm"},
              {"Est", "stats"},      {"Eai", "pkginactive"},
              {"Eaa", "pkgactive"},  {"Etw", "tmpwhitelist"},
              {"Esw", "screenwake"}, {"Ewa", "wakeupap"},
              {"Elw", "longwake"},   {"Eec", "est_capacity"},
              {"Esc", "state"},      {"Eds", "display_state_changed"},
          }));
  auto result = checkin_event_name_to_enum.ref().find(short_name);
  if (result == checkin_event_name_to_enum.ref().end()) {
    return base::ErrStatus("Failed to find historty event name mapping");
  }
  return result->second;
}

struct StateStringTranslationInfo {
  const std::string long_name;
  const std::unordered_map<base::StringView,
                           int64_t,
                           base::MurmurHash<base::StringView>>
      short_string_to_value;
};

base::StatusOr<std::string> GetStateAndValueFromShortName(
    base::StringView state_short_name,
    base::StringView value_short_name,
    int64_t* value_out) {
  // Mappings of all the state checkin names from BatteryStats.java and their
  // corresponding value mappings
  static const base::NoDestructor<
      std::unordered_map<base::StringView, StateStringTranslationInfo,
                         base::MurmurHash<base::StringView>>>
      checkin_state_name_to_enum_and_values(
          std::unordered_map<base::StringView, StateStringTranslationInfo,
                             base::MurmurHash<base::StringView>>(
              {{"r", {"running", {}}},
               {"w", {"wake_lock", {}}},
               {"s", {"sensor", {}}},
               {"g", {"gps", {}}},
               {"Wl", {"wifi_full_lock", {}}},
               {"Ws", {"wifi_scan", {}}},
               {"Wm", {"wifi_multicast", {}}},
               {"Wr", {"wifi_radio", {}}},
               {"Pr", {"mobile_radio", {}}},
               {"Psc", {"phone_scanning", {}}},
               {"a", {"audio", {}}},
               {"S", {"screen", {}}},
               {"BP", {"plugged", {}}},
               {"Sd", {"screen_doze", {}}},
               {"Pcn",
                {"data_conn",
                 {
                     {"oos", 0},     {"gprs", 1},    {"edge", 2},
                     {"umts", 3},    {"cdma", 4},    {"evdo_0", 5},
                     {"evdo_A", 6},  {"1xrtt", 7},   {"hsdpa", 8},
                     {"hsupa", 9},   {"hspa", 10},   {"iden", 11},
                     {"evdo_b", 12}, {"lte", 13},    {"ehrpd", 14},
                     {"hspap", 15},  {"gsm", 16},    {"td_scdma", 17},
                     {"iwlan", 18},  {"lte_ca", 19}, {"nr", 20},
                     {"emngcy", 21}, {"other", 22},
                 }}},
               {"Pst",
                {"phone_state",
                 {
                     {"in", 0},
                     {"out", 1},
                     {"em", 2},
                     {"off", 3},
                 }}},
               {"Pss", {"phone_signal_strength", {}}},
               {"Sb", {"brightness", {}}},
               {"ps", {"power_save", {}}},
               {"v", {"video", {}}},
               {"Ww", {"wifi_running", {}}},
               {"W", {"wifi", {}}},
               {"fl", {"flashlight", {}}},
               {"di",
                {"device_idle",
                 {
                     {"off", 0},
                     {"light", 1},
                     {"full", 2},
                     {"???", 3},
                 }}},
               {"ch", {"charging", {}}},
               {"Ud", {"usb_data", {}}},
               {"Pcl", {"phone_in_call", {}}},
               {"b", {"bluetooth", {}}},
               {"Wss", {"wifi_signal_strength", {}}},
               {"Wsp",
                {"wifi_suppl",
                 {
                     {"inv", 0},
                     {"dsc", 1},
                     {"dis", 2},
                     {"inact", 3},
                     {"scan", 4},
                     {"auth", 5},
                     {"ascing", 6},
                     {"asced", 7},
                     {"4-way", 8},
                     {"group", 9},
                     {"compl", 10},
                     {"dorm", 11},
                     {"uninit", 12},
                 }}},
               {"ca", {"camera", {}}},
               {"bles", {"ble_scan", {}}},
               {"Chtp", {"cellular_high_tx_power", {}}},
               {"Gss",
                {"gps_signal_quality",
                 {
                     {"poor", 0},
                     {"good", 1},
                     {"none", 2},
                 }}},
               {"nrs", {"nr_state", {}}}}));

  auto result =
      checkin_state_name_to_enum_and_values.ref().find(state_short_name);
  if (result == checkin_state_name_to_enum_and_values.ref().end()) {
    return base::ErrStatus("Failed to find state short to long name mapping");
  }

  StateStringTranslationInfo translation_info = result->second;

  // If caller isn't requesting a value, just return the item type.
  if (value_out == nullptr) {
    return translation_info.long_name;
  }

  // If the value short name is already a number, just do a direct conversion
  std::optional<int64_t> possible_int_value =
      base::StringViewToInt64(value_short_name);
  if (possible_int_value.has_value()) {
    *value_out = possible_int_value.value();
    return translation_info.long_name;
  }
  // value has a non-numerical string, so translate it
  auto short_name_mapping =
      translation_info.short_string_to_value.find(value_short_name);
  if (short_name_mapping == translation_info.short_string_to_value.end()) {
    return base::ErrStatus("Failed to translate value for state");
  }
  *value_out = short_name_mapping->second;
  return translation_info.long_name;
}

base::StatusOr<int64_t> StringToStatusOrInt64(base::StringView str) {
  std::optional<int64_t> possible_result = base::StringViewToInt64(str);
  if (!possible_result.has_value()) {
    return base::ErrStatus("Failed to convert string to int64_t");
  }
  return possible_result.value();
}

// Parses a uid as printed by Android's UserHandle.formatUid() back into the
// raw integer uid: `1000` stays as is, `u<user>a<n>` is an app uid,
// `u<user>i<n>` an isolated uid, `u<user>ai<n>` an app zygote isolated uid and
// `u<user>s<n>` a system uid of a secondary user.
base::StatusOr<int64_t> ParseFormattedUid(base::StringView uid) {
  if (!base::StartsWith(uid, "u")) {
    return StringToStatusOrInt64(uid);
  }
  // Constants from frameworks/base/core/java/android/os/{UserHandle,Process}.
  static constexpr int64_t kPerUserRange = 100000;
  static constexpr int64_t kFirstApplicationUid = 10000;
  static constexpr int64_t kFirstAppZygoteIsolatedUid = 90000;
  static constexpr int64_t kFirstIsolatedUid = 99000;

  size_t type_start = 1;
  while (type_start < uid.size() && uid.at(type_start) >= '0' &&
         uid.at(type_start) <= '9') {
    ++type_start;
  }
  ASSIGN_OR_RETURN(int64_t user_id,
                   StringToStatusOrInt64(uid.substr(1, type_start - 1)));
  base::StringView rest = uid.substr(type_start);
  int64_t app_id_base;
  size_t type_len;
  if (base::StartsWith(rest, "ai")) {
    app_id_base = kFirstAppZygoteIsolatedUid;
    type_len = 2;
  } else if (base::StartsWith(rest, "a")) {
    app_id_base = kFirstApplicationUid;
    type_len = 1;
  } else if (base::StartsWith(rest, "i")) {
    app_id_base = kFirstIsolatedUid;
    type_len = 1;
  } else if (base::StartsWith(rest, "s")) {
    app_id_base = 0;
    type_len = 1;
  } else {
    return base::ErrStatus("Unknown formatted uid type");
  }
  ASSIGN_OR_RETURN(int64_t app_id_offset,
                   StringToStatusOrInt64(rest.substr(type_len)));
  return user_id * kPerUserRange + app_id_base + app_id_offset;
}

// A history string value resolved to a (uid, string) pair.
//
// Values referencing the history string pool are plain pool indices (e.g.
// `Etp=12`). When the pool overflows, BatteryStats emits the value inline as
// `uid:"string"` instead (e.g. `+Esc=10324:"sensor:0x101001e"` or
// `+Ejb=u0a135:".../SystemJobService"`). Formatted uids (e.g. `u0a135`) are
// converted back to raw uids (e.g. `10135`) so that inline and pool values
// for the same app produce the same names.
struct ResolvedHistoryString {
  // The uid, either from the string pool or from the inline value.
  int64_t uid;
  // The string, either from the string pool or decoded from the inline value.
  // Points into the pool, the value or the caller provided storage, so it is
  // only valid while those are.
  base::StringView str;
};

// Resolves `value` to a (uid, string) pair. `unescaped` provides storage for
// inline strings which need unescaping; other strings are not copied.
base::StatusOr<ResolvedHistoryString> ResolveHistoryString(
    AndroidBatteryStatsHistoryStringTracker* tracker,
    base::StringView value,
    std::string* unescaped) {
  size_t sep = value.find(':');
  if (sep != base::StringView::npos) {
    // Inline pool-overflow value of the form `uid:"string"`.
    ASSIGN_OR_RETURN(int64_t uid, ParseFormattedUid(value.substr(0, sep)));
    base::StringView str = value.substr(sep + 1);
    if (str.size() >= 2 && str.at(0) == '"' && str.at(str.size() - 1) == '"') {
      str = str.substr(1, str.size() - 2);
      // Android's checkin writer escapes embedded quotes by doubling them.
      if (str.find("\"\"") != base::StringView::npos) {
        *unescaped = base::ReplaceAll(str.ToStdString(), "\"\"", "\"");
        str = base::StringView(*unescaped);
      }
    }
    return ResolvedHistoryString{uid, str};
  }
  ASSIGN_OR_RETURN(int64_t hsp_index, StringToStatusOrInt64(value));
  if (!tracker->HasIndex(hsp_index)) {
    return base::ErrStatus("History string pool index out of range");
  }
  return ResolvedHistoryString{tracker->GetUid(hsp_index),
                               base::StringView(tracker->GetString(hsp_index))};
}

// Builds the name of a slice for a history string value, e.g.
// `+job=10135:"com.foo/.BarService"`. Not using a StackString as inline
// values can be arbitrarily long.
std::string HistoryStringSliceName(base::StringView prefix,
                                   base::StringView name,
                                   const ResolvedHistoryString& resolved) {
  std::string slice_name = prefix.ToStdString();
  slice_name.append(name.data(), name.size());
  slice_name += '=';
  slice_name += std::to_string(resolved.uid);
  slice_name += ":\"";
  slice_name.append(resolved.str.data(), resolved.str.size());
  slice_name += '"';
  return slice_name;
}

// Slice tracks for battery stats history events, one per event name.
constexpr auto kBatteryStatsSliceBlueprint = tracks::SliceBlueprint(
    "battery_stats",
    tracks::Dimensions(tracks::StringDimensionBlueprint("bstats_item_name")),
    tracks::FnNameBlueprint([](base::StringView item) {
      return base::StackString<1024>("battery_stats.%.*s", int(item.size()),
                                     item.data());
    }));

}  // namespace

AndroidDumpstateEventParser::~AndroidDumpstateEventParser() = default;

void AndroidDumpstateEventParser::Parse(int64_t ts,
                                        AndroidDumpstateEvent event) {
  switch (event.type) {
    case AndroidDumpstateEvent::EventType::kBatteryStatsHistoryEvent:
      ProcessBatteryStatsHistoryItem(ts, event.raw_event);
      return;
    case AndroidDumpstateEvent::EventType::kNull:
      return;
  }
}

base::Status AndroidDumpstateEventParser::ProcessBatteryStatsHistoryItem(
    int64_t ts,
    const std::string& raw_event) {
  // Split the key and value on the first '=' only: inline pool-overflow
  // strings may themselves contain '=' (e.g. `+Etw=1000:"a=b"`).
  base::StringView raw_view(raw_event);
  size_t eq = raw_view.find('=');
  TokenizedBatteryStatsHistoryItem item;
  item.ts = ts;
  if (eq == base::StringView::npos) {
    item.key = raw_view;
    item.value = "";
  } else {
    item.key = raw_view.substr(0, eq);
    item.value = raw_view.substr(eq + 1);
  }
  item.prefix = "";
  if (item.key.size() > 0 && (item.key.at(0) == '+' || item.key.at(0) == '-')) {
    item.prefix = item.key.substr(0, 1);
    item.key = item.key.substr(1);
  }

  // Attempt to parse the input with each sub-parser until we find one that can
  // Successfully parse the event.
  bool parsed = false;

  // Attempt to parse the the event as a battery stats Event ("E" prefix)
  ASSIGN_OR_RETURN(parsed, ProcessBatteryStatsHistoryEvent(item));
  if (parsed) {
    return base::OkStatus();
  }

  // Attempt to parse the the event as a battery stats state
  ASSIGN_OR_RETURN(parsed, ProcessBatteryStatsHistoryState(item));
  if (parsed) {
    return base::OkStatus();
  }

  // Attempt to parse the event as a battery stats battery counter
  ASSIGN_OR_RETURN(parsed, ProcessBatteryStatsHistoryBatteryCounter(item));
  if (parsed) {
    return base::OkStatus();
  }

  // Attempt to parse any wakelock events (eg. +w=123)
  ASSIGN_OR_RETURN(parsed, ProcessBatteryStatsHistoryWakeLocks(item));
  if (parsed) {
    return base::OkStatus();
  }

  // Attempt to parse any wakeup reason events (eg. wr=123)
  ASSIGN_OR_RETURN(parsed, ProcessBatteryStatsHistoryWakeupReason(item));
  if (parsed) {
    return base::OkStatus();
  }

  // Attempt to parse any CPU step detail events (eg. Dpst=... or Dcpu=...)
  ASSIGN_OR_RETURN(parsed, ProcessBatteryStatsHistoryCpuStep(item));
  if (parsed) {
    return base::OkStatus();
  }

  return base::ErrStatus("Unhandled battery stats event");
}

base::StatusOr<bool>
AndroidDumpstateEventParser::ProcessBatteryStatsHistoryEvent(
    const TokenizedBatteryStatsHistoryItem& item) {
  if (!base::StartsWith(item.key, "E")) {
    return false;
  }
  // Process a history event
  ASSIGN_OR_RETURN(std::string item_name, GetEventFromShortName(item.key));
  std::string unescaped;
  ASSIGN_OR_RETURN(
      ResolvedHistoryString resolved,
      ResolveHistoryString(history_string_tracker_, item.value, &unescaped));

  StringId name_id = context_->storage->InternString(HistoryStringSliceName(
      item.prefix, base::StringView(item_name), resolved));
  TrackId track_id = context_->track_tracker->InternTrack(
      kBatteryStatsSliceBlueprint,
      tracks::Dimensions(base::StringView(item_name)));
  context_->slice_tracker->Scoped(item.ts, track_id, kNullStringId, name_id, 0);
  return true;
}

base::StatusOr<bool>
AndroidDumpstateEventParser::ProcessBatteryStatsHistoryState(
    const TokenizedBatteryStatsHistoryItem& item) {
  // Process a history state of the form "+state" or "-state"
  if (!item.prefix.empty() && item.value.empty()) {
    // To match behavior of the battery stats atrace implementation, avoid
    // including Wakelock events in the trace as counters.
    if (item.key == "w") {
      return true;
    }

    ASSIGN_OR_RETURN(std::string item_name,
                     GetStateAndValueFromShortName(item.key, "", nullptr));
    TrackId track = context_->track_tracker->InternTrack(
        tracks::kAndroidBatteryStatsBlueprint,
        tracks::Dimensions(
            base::StringView(std::string("battery_stats.").append(item_name))));
    context_->event_tracker->PushCounter(
        item.ts, (item.prefix == "+") ? 1.0 : 0.0, track);
    // Also add a screen events to the screen state track
    if (item_name == "screen") {
      track = context_->track_tracker->InternTrack(
          tracks::kAndroidScreenStateBlueprint);
      // battery_stats.screen event is 0 for off and 1 for on, but the
      // ScreenState track uses the convention 1 for off and 2 for on, so add
      // 1 to the current counter value.
      context_->event_tracker->PushCounter(
          item.ts, static_cast<double>((item.prefix == "+") ? 2.0 : 1.0),
          track);
    }

    return true;
  } else if (item.prefix.empty() && !item.value.empty()) {
    int64_t counter_value;
    base::StatusOr<std::string> possible_history_state_item =
        GetStateAndValueFromShortName(item.key, item.value, &counter_value);
    if (possible_history_state_item.ok()) {
      std::string item_name = possible_history_state_item.value();
      TrackId counter_track = context_->track_tracker->InternTrack(
          tracks::kAndroidBatteryStatsBlueprint,
          tracks::Dimensions(base::StringView(
              std::string("battery_stats.").append(item_name))));
      context_->event_tracker->PushCounter(
          item.ts, static_cast<double>(counter_value), counter_track);
      return true;
    } else {
      return false;
    }
  } else {
    return false;
  }
}

base::StatusOr<bool>
AndroidDumpstateEventParser::ProcessBatteryStatsHistoryBatteryCounter(
    const TokenizedBatteryStatsHistoryItem& item) {
  if (!item.prefix.empty() || item.value.empty() ||
      !base::StartsWith(item.key, "B")) {
    return false;
  }
  // AndroidProbesParser will use the empty string for the battery name if no
  // battery name is associated with the data, which is common on most pixel
  // phones. Adopt the same convention here. Battery stats does not provide
  // a battery name in the checking format, so we'll always have an unknown
  // battery.
  const base::StringView kUnknownBatteryName = "";

  // process history state of form "state=12345" or "state=abcde"
  TrackId counter_track;
  int64_t counter_value;
  // Divides `counter_value` to convert it into the unit of the track.
  double counter_divisor = 1.0;
  if (item.key == "Bl") {
    counter_track = context_->track_tracker->InternTrack(
        tracks::kBatteryCounterBlueprint,
        tracks::Dimensions(kUnknownBatteryName, "capacity_pct"));
    ASSIGN_OR_RETURN(counter_value, StringToStatusOrInt64(item.value));
  } else if (item.key == "Bcc") {
    counter_track = context_->track_tracker->InternTrack(
        tracks::kBatteryCounterBlueprint,
        tracks::Dimensions(kUnknownBatteryName, "charge_uah"));
    ASSIGN_OR_RETURN(counter_value, StringToStatusOrInt64(item.value));
    // battery stats gives us charge in milli-amp-hours, but the track
    // expects the value to be in micro-amp-hours
    counter_value *= 1000;
  } else if (item.key == "Bv") {
    counter_track = context_->track_tracker->InternTrack(
        tracks::kBatteryCounterBlueprint,
        tracks::Dimensions(kUnknownBatteryName, "voltage_uv"));
    ASSIGN_OR_RETURN(counter_value, StringToStatusOrInt64(item.value));
    // battery stats gives us charge in milli-volts, but the track
    // expects the value to be in micro-volts
    counter_value *= 1000;
  } else if (item.key == "Bt") {
    counter_track = context_->track_tracker->InternTrack(
        tracks::kBatteryCounterBlueprint,
        tracks::Dimensions(kUnknownBatteryName, "temperature_c"));
    ASSIGN_OR_RETURN(counter_value, StringToStatusOrInt64(item.value));
    // battery stats gives us the temperature in tenths of a degree Celsius,
    // but the track expects the value to be in degrees Celsius.
    counter_divisor = 10.0;
  } else if (item.key == "Bs") {
    static constexpr auto kBatteryStatusBlueprint = tracks::CounterBlueprint(
        "battery_status", tracks::UnknownUnitBlueprint(),
        tracks::DimensionBlueprints(),
        tracks::StaticNameBlueprint("BatteryStatus"));
    counter_track =
        context_->track_tracker->InternTrack(kBatteryStatusBlueprint);
    switch (item.value.at(0)) {
      case '?':
        counter_value = 1;  // BatteryManager.BATTERY_STATUS_UNKNOWN
        break;
      case 'c':
        counter_value = 2;  // BatteryManager.BATTERY_STATUS_CHARGING
        break;
      case 'd':
        counter_value = 3;  // BatteryManager.BATTERY_STATUS_DISCHARGING
        break;
      case 'n':
        counter_value = 4;  // BatteryManager.BATTERY_STATUS_NOT_CHARGING
        break;
      case 'f':
        counter_value = 5;  // BatteryManager.BATTERY_STATUS_FULL
        break;
      default:
        PERFETTO_ELOG("unknown battery status: %c", item.value.at(0));
        counter_value = 0;  // not a valid enum
    }
  } else if (item.key == "Bp") {
    static constexpr auto kPluggedStatusBluePrint = tracks::CounterBlueprint(
        "battery_plugged_status", tracks::UnknownUnitBlueprint(),
        tracks::DimensionBlueprints(), tracks::StaticNameBlueprint("PlugType"));
    counter_track =
        context_->track_tracker->InternTrack(kPluggedStatusBluePrint);
    switch (item.value.at(0)) {
      case 'n':
        counter_value = 0;  // BatteryManager.BATTERY_PLUGGED_NONE
        break;
      case 'a':
        counter_value = 1;  // BatteryManager.BATTERY_PLUGGED_AC
        break;
      case 'u':
        counter_value = 2;  // BatteryManager.BATTERY_PLUGGED_USB
        break;
      case 'w':
        counter_value = 4;  // BatteryManager.BATTERY_PLUGGED_WIRELESS
        break;
      default:
        counter_value = 0;  // BatteryManager.BATTERY_PLUGGED_NONE
    }
  } else {
    return false;
  }

  context_->event_tracker->PushCounter(
      item.ts, static_cast<double>(counter_value) / counter_divisor,
      counter_track);
  return true;
}

base::StatusOr<bool>
AndroidDumpstateEventParser::ProcessBatteryStatsHistoryWakeLocks(
    const TokenizedBatteryStatsHistoryItem& item) {
  if (item.prefix.empty() || item.key != "w" || item.value.empty()) {
    return false;
  }
  // We can only support wakeup parsing on battery stats ver 36+ since on
  // older versions the "-w" event does not have a history string
  // associated with it. This history string is needed to pair the "-w" with
  // its "+w".
  if (history_string_tracker_->battery_stats_version() < 36) {
    return base::ErrStatus("Wakelocks unsupported on batterystats ver < 36");
  }

  static constexpr auto kBlueprint = TrackCompressor::SliceBlueprint(
      "dumpstate_wakelocks", tracks::DimensionBlueprints(),
      tracks::StaticNameBlueprint("WakeLocks"));

  std::string unescaped;
  ASSIGN_OR_RETURN(
      ResolvedHistoryString resolved,
      ResolveHistoryString(history_string_tracker_, item.value, &unescaped));
  // The (uid, string) pair disambiguates overlapping wakelocks. It is used
  // rather than the pool index so that a begin and an end match even when one
  // is a pool value and the other an inline value (e.g. across a pool
  // overflow).
  const auto cookie = static_cast<int64_t>(
      base::FnvHasher::Combine(resolved.uid, resolved.str));
  if (item.prefix == "+") {
    StringId name_id = context_->storage->InternString(resolved.str);
    TrackId id = context_->track_compressor->InternBegin(
        kBlueprint, tracks::Dimensions(), cookie);
    context_->slice_tracker->Begin(item.ts, id, kNullStringId, name_id);
  } else {
    TrackId id = context_->track_compressor->InternEnd(
        kBlueprint, tracks::Dimensions(), cookie);
    context_->slice_tracker->End(item.ts, id);
  }
  return true;
}

base::StatusOr<bool>
AndroidDumpstateEventParser::ProcessBatteryStatsHistoryWakeupReason(
    const TokenizedBatteryStatsHistoryItem& item) {
  if (item.key != "wr" || item.value.empty()) {
    return false;
  }
  std::string unescaped;
  ASSIGN_OR_RETURN(
      ResolvedHistoryString resolved,
      ResolveHistoryString(history_string_tracker_, item.value, &unescaped));

  StringId name_id = context_->storage->InternString(
      HistoryStringSliceName("", "wakeup", resolved));
  TrackId track_id = context_->track_tracker->InternTrack(
      kBatteryStatsSliceBlueprint,
      tracks::Dimensions(base::StringView("wakeup")));
  context_->slice_tracker->Scoped(item.ts, track_id, kNullStringId, name_id, 0);
  return true;
}

base::StatusOr<bool>
AndroidDumpstateEventParser::ProcessBatteryStatsHistoryCpuStep(
    const TokenizedBatteryStatsHistoryItem& item) {
  // Dpst=user,system,iowait,irq,softirq,idle[,SubsystemPowerState ...].
  // Only the first six /proc/stat fields are parsed; any trailing subsystem
  // power state text is ignored.
  static constexpr const char* kDpstCounterNames[] = {
      "battery_stats.cpu_user_ms",    "battery_stats.cpu_system_ms",
      "battery_stats.cpu_iowait_ms",  "battery_stats.cpu_irq_ms",
      "battery_stats.cpu_softirq_ms", "battery_stats.cpu_idle_ms",
  };
  // Dcpu=user:system[/uid:utime:stime...]. Only the total user/system times
  // are parsed; per-uid details are ignored.
  static constexpr const char* kDcpuCounterNames[] = {
      "battery_stats.process_user_ms",
      "battery_stats.process_system_ms",
  };

  base::StringView fields = item.value;
  char separator;
  const char* const* counter_names;
  size_t counter_count;
  if (item.key == "Dpst") {
    separator = ',';
    counter_names = kDpstCounterNames;
    counter_count = base::ArraySize(kDpstCounterNames);
  } else if (item.key == "Dcpu") {
    size_t uids_start = fields.find('/');
    if (uids_start != base::StringView::npos) {
      fields = fields.substr(0, uids_start);
    }
    separator = ':';
    counter_names = kDcpuCounterNames;
    counter_count = base::ArraySize(kDcpuCounterNames);
  } else {
    return false;
  }

  // The values are deltas accumulated over the step. The reader timestamps
  // these events at the start of the step, so each counter sample covers the
  // interval it was measured over.
  // Values are in 1/100ths of a second; convert to milliseconds.
  static constexpr int64_t kJiffiesToMs = 10;
  base::StringViewSplitter splitter(fields, separator);
  for (size_t i = 0; i < counter_count; ++i) {
    base::StringView field = splitter.NextToken();
    if (field.empty()) {
      return base::ErrStatus("Malformed %.*s cpu step event",
                             static_cast<int>(item.key.size()),
                             item.key.data());
    }
    ASSIGN_OR_RETURN(int64_t jiffies, StringToStatusOrInt64(field));
    TrackId counter_track = context_->track_tracker->InternTrack(
        tracks::kAndroidBatteryStatsBlueprint,
        tracks::Dimensions(base::StringView(counter_names[i])));
    context_->event_tracker->PushCounter(
        item.ts, static_cast<double>(jiffies * kJiffiesToMs), counter_track);
  }
  return true;
}

}  // namespace perfetto::trace_processor
