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

#include "src/trace_processor/importers/android_bugreport/android_battery_stats_reader.h"

#include <chrono>
#include <cstdint>
#include <ctime>
#include <memory>
#include <optional>
#include <utility>

#include "perfetto/base/status.h"
#include "perfetto/ext/base/status_macros.h"
#include "perfetto/ext/base/status_or.h"
#include "perfetto/ext/base/string_utils.h"
#include "perfetto/ext/base/string_view.h"
#include "perfetto/ext/base/string_view_splitter.h"
#include "protos/perfetto/trace/clock_snapshot.pbzero.h"
#include "src/trace_processor/importers/android_bugreport/android_battery_stats_history_string_tracker.h"
#include "src/trace_processor/importers/android_bugreport/android_dumpstate_event.h"
#include "src/trace_processor/importers/android_bugreport/android_dumpstate_event_parser.h"
#include "src/trace_processor/importers/common/clock_tracker.h"
#include "src/trace_processor/sorter/trace_sorter.h"
#include "src/trace_processor/types/trace_processor_context.h"

namespace perfetto::trace_processor {

namespace {

base::StatusOr<int64_t> StringToStatusOrInt64(base::StringView str) {
  std::optional<int64_t> possible_result = base::StringViewToInt64(str);
  if (!possible_result.has_value()) {
    return base::ErrStatus("Failed to convert string to int64_t");
  }
  return possible_result.value();
}

// Iterates over the items of a `9,h,...` history line, splitting on commas
// while honouring double-quoted regions: when the history string pool
// overflows, values are emitted inline as `uid:"string"` and the string itself
// may contain commas (e.g. `+Etw=1000:"broadcast:1000:...,reason:..."`).
//
// A `Dpst=` item is special: the /proc/stat fields and the trailing free-text
// subsystem power state are comma-separated on the same line
// (`9,h,0,Dpst=u,s,io,irq,softirq,idle,SubsystemPowerState ...`), so the item
// extends to the end of the line and consumes everything after it.
//
// An unbalanced quote (e.g. in a truncated or badly redacted value) must not
// swallow the rest of the line: such an item ends at the next comma instead.
class HistoryItemIterator {
 public:
  explicit HistoryItemIterator(base::StringView items) : items_(items) {}

  // Returns the next item, or std::nullopt once all items have been returned.
  std::optional<base::StringView> Next() {
    if (done_) {
      return std::nullopt;
    }
    if (base::StartsWith(items_.substr(pos_), "Dpst=")) {
      return Finish();
    }
    bool in_quotes = false;
    for (size_t i = pos_; i < items_.size(); ++i) {
      char c = items_.at(i);
      if (c == '"') {
        in_quotes = !in_quotes;
      } else if (c == ',' && !in_quotes) {
        return Advance(i);
      }
    }
    size_t comma = in_quotes ? items_.find(',', pos_) : base::StringView::npos;
    return comma == base::StringView::npos ? Finish() : Advance(comma);
  }

 private:
  // Returns the item ending at the comma at `end` and moves past the comma.
  base::StringView Advance(size_t end) {
    base::StringView item = items_.substr(pos_, end - pos_);
    pos_ = end + 1;
    return item;
  }

  // Returns the item extending to the end of the line.
  base::StringView Finish() {
    done_ = true;
    return items_.substr(pos_);
  }

  const base::StringView items_;
  size_t pos_ = 0;
  bool done_ = false;
};
}  // namespace

AndroidBatteryStatsReader::AndroidBatteryStatsReader(
    TraceProcessorContext* context)
    : context_(context),
      history_string_tracker_(
          std::make_unique<AndroidBatteryStatsHistoryStringTracker>()),
      stream_(context->sorter->CreateStream(
          std::make_unique<AndroidDumpstateEventParser>(
              context,
              history_string_tracker_.get()))) {}

AndroidBatteryStatsReader::~AndroidBatteryStatsReader() = default;

base::Status AndroidBatteryStatsReader::ParseLine(base::StringView line) {
  base::StringViewSplitter splitter(line, ',');

  // consume the legacy version number which we expect to be at the start of
  // every line.
  if (splitter.NextToken() != "9") {
    return base::ErrStatus("Unexpected start of battery stats checkin line");
  }

  base::StringView possible_event_type = splitter.NextToken();

  if (possible_event_type == "hsp") {
    ASSIGN_OR_RETURN(int64_t index,
                     StringToStatusOrInt64(splitter.NextToken()));
    std::optional<int32_t> possible_uid =
        base::StringViewToInt32(splitter.NextToken());
    if (!possible_uid) {
      // This can happen if the bugreport is redacted incorrectly (i.e.
      // '[PHONE_NUMBER]').
      return base::OkStatus();
    }

    // the next element is quoted and can contain commas. Instead of
    // implementing general logic to parse quoted CSV elements just grab the
    // rest of the line, which is possible since this element should be the
    // last one on the line.
    base::StringView remainder = splitter.remainder();
    // remove the leading and trailing quotes from the hsp string
    size_t substr_start = remainder.find('"') + 1;
    size_t substr_end = remainder.rfind('"');
    base::StringView hsp_string =
        remainder.substr(substr_start, substr_end - substr_start);
    history_string_tracker_->SetStringPoolItem(index, possible_uid.value(),
                                               hsp_string.ToStdString());
  } else if (possible_event_type == "h") {
    const base::StringView time_adjustment_marker = ":TIME:";
    const base::StringView possible_timestamp = splitter.NextToken();
    size_t time_marker_index = possible_timestamp.find(time_adjustment_marker);
    if (time_marker_index != base::StringView::npos) {
      // Special case timestamp adjustment event.
      ASSIGN_OR_RETURN(int64_t new_timestamp_ms,
                       StringToStatusOrInt64(possible_timestamp.substr(
                           time_marker_index + time_adjustment_marker.size())));
      if (possible_timestamp.find(":RESET") != base::StringView::npos) {
        // Stats were reset: CPU steps start over from here.
        dpst_step_start_ms_ = new_timestamp_ms;
        dcpu_step_start_ms_ = new_timestamp_ms;
      } else {
        // Wall clock change (`<delta>:TIME:<wall>`): keep the elapsed time of
        // the step in progress, including the delta of this record.
        ASSIGN_OR_RETURN(int64_t delta,
                         StringToStatusOrInt64(possible_timestamp.substr(
                             0, possible_timestamp.find(':'))));
        const int64_t shift_ms =
            new_timestamp_ms - (current_timestamp_ms_ + delta);
        for (auto* step_start : {&dpst_step_start_ms_, &dcpu_step_start_ms_}) {
          *step_start = step_start->has_value() ? **step_start + shift_ms
                                                : new_timestamp_ms;
        }
      }
      current_timestamp_ms_ = new_timestamp_ms;
      return base::OkStatus();
    }
    size_t command_index = possible_timestamp.find(':');
    if (command_index != base::StringView::npos) {
      // Other `<delta>:<COMMAND>` records (e.g. START, SHUTDOWN, *OVERFLOW*)
      // have no items, but the time delta still has to be accounted for.
      ASSIGN_OR_RETURN(
          int64_t delta,
          StringToStatusOrInt64(possible_timestamp.substr(0, command_index)));
      current_timestamp_ms_ += delta;
      if (possible_timestamp.substr(command_index) == ":START") {
        // Device boot: CPU steps start over from here.
        dpst_step_start_ms_ = current_timestamp_ms_;
        dcpu_step_start_ms_ = current_timestamp_ms_;
      }
      return base::OkStatus();
    }
    ASSIGN_OR_RETURN(int64_t parsed_timestamp_delta,
                     StringToStatusOrInt64(possible_timestamp));
    current_timestamp_ms_ += parsed_timestamp_delta;
    // If the history doesn't start with a RESET, START or TIME, its first
    // line is the best approximation of where the first CPU step started.
    for (auto* step_start : {&dpst_step_start_ms_, &dcpu_step_start_ms_}) {
      if (!step_start->has_value()) {
        *step_start = current_timestamp_ms_;
      }
    }
    HistoryItemIterator items(splitter.remainder());
    for (auto next = items.Next(); next.has_value(); next = items.Next()) {
      base::StringView item = *next;
      if (item.empty()) {
        continue;
      }
      std::optional<int64_t>* step_start = nullptr;
      if (base::StartsWith(item, "Dpst=")) {
        step_start = &dpst_step_start_ms_;
      } else if (base::StartsWith(item, "Dcpu=")) {
        step_start = &dcpu_step_start_ms_;
      }
      int64_t event_ts_ms = current_timestamp_ms_;
      if (step_start) {
        // Timestamp the step at its start so the deltas it carries cover the
        // interval they were measured over, and start the next step here.
        event_ts_ms = **step_start;
        *step_start = current_timestamp_ms_;
      }
      RETURN_IF_ERROR(ProcessBatteryStatsHistoryEvent(item, event_ts_ms));
    }

  } else if (possible_event_type == "0") {
    const base::StringView metadata_type = splitter.NextToken();
    if (metadata_type == "i") {
      const base::StringView info_type = splitter.NextToken();
      if (info_type == "vers") {
        ASSIGN_OR_RETURN(int64_t battery_stats_version,
                         StringToStatusOrInt64(splitter.NextToken()));
        history_string_tracker_->battery_stats_version(
            static_cast<uint32_t>(battery_stats_version));
      }
    }
  } else {
    // TODO Implement UID parsing and other kinds of events.
  }

  return base::OkStatus();
}

base::Status AndroidBatteryStatsReader::ProcessBatteryStatsHistoryEvent(
    base::StringView raw_event,
    int64_t event_ts_ms) {
  AndroidDumpstateEvent event{
      AndroidDumpstateEvent::EventType::kBatteryStatsHistoryEvent,
      raw_event.ToStdString()};
  return SendToSorter(std::chrono::milliseconds(event_ts_ms), event);
}

base::Status AndroidBatteryStatsReader::SendToSorter(
    std::chrono::nanoseconds event_ts,
    AndroidDumpstateEvent event) {
  std::optional<int64_t> trace_ts = context_->clock_tracker->ToTraceTime(
      ClockId::Machine(protos::pbzero::ClockSnapshot::Clock::REALTIME),
      event_ts.count());
  if (trace_ts) {
    stream_->Push(*trace_ts, std::move(event));
  }
  return base::OkStatus();
}

void AndroidBatteryStatsReader::EndOfStream(base::StringView) {}

}  // namespace perfetto::trace_processor
