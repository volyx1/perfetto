#!/usr/bin/env python3
# Copyright (C) 2024 The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

from python.generators.diff_tests.testing import Csv
from python.generators.diff_tests.testing import DiffTestBlueprint
from python.generators.diff_tests.testing import RawText
from python.generators.diff_tests.testing import TestSuite

EXAMPLE_CHECKIN = """9,0,i,vers,36,214,AP1A.240305.019.A1,AP2A.240805.005.S4
9,hsp,0,10216,"com.android.chrome"
9,hsp,1,1001,"*telephony-radio*"
9,hsp,2,10238,"*alarm*"
9,hsp,3,1002,"*telephony-radio*"
9,h,0:RESET:TIME:1732816430344
9,h,0,Bl=100,Bs=d,Bh=g,Bp=n,Bt=251,Bv=4395,Bcc=4263,Mrc=0,Wrc=0,+r,+w,+s,+Wr,+S,+BP,Pcn=lte,Pss=3,+W,Wss=4,Wsp=compl,+Chtp,Gss=none,nrs=1,Etp=0
9,h,10,+w=1
9,h,10,-w=1
9,h,10,+w=1
9,h,10,+w=2
9,h,10,-w=1
9,h,10,-w=2
9,h,10,+w=1
9,h,10,+w=3
9,h,10,-w=1
9,h,10,-w=3
"""

# Same as above but with CRLF line endings, as found in some bugreports.
EXAMPLE_CHECKIN_CRLF = EXAMPLE_CHECKIN.replace("\n", "\r\n")

# When the history string pool overflows, values are emitted inline as
# `uid:"string"` instead of as pool indices.
EXAMPLE_CHECKIN_INLINE = """9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,hsp,0,1000,"*alarm*"
9,h,0:RESET:TIME:1732816430344
9,h,10,+Ejb=u0a135:"com.foo/.BarService"
9,h,10,-Ejb=u0a135:"com.foo/.BarService"
9,h,10,+Ejb=0
9,h,10,+w=u0a287:"GCoreFlp"
9,h,10,-w=u0a287:"GCoreFlp"
9,h,10,+Etw=1000:"broadcast:1000:action.COMPLETED,reason:foo"
"""

EXAMPLE_CHECKIN_HISTORY_ITEMS = """9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,hsp,0,0,"474 btpower_hostwake_isr"
9,hsp,1,1000,"*alarm*"
9,h,0:RESET:TIME:1732816430344
9,h,0,Bl=61,Bs=d,Bp=n,Bt=325,Bv=3950,Bcc=2688,+r,+S
9,h,10,wr=0
9,h,10,wr=0:"custom reason"
9,h,10,+Esc=10324:"sensor:0x101001e"
9,h,10,-Esc=10324:"sensor:0x101001e"
9,h,10,+Eds=1
9,h,10,-Eds=1
"""

# Two CPU steps separated by a wall clock change. Each step's deltas are
# timestamped at the start of the step: the first one at the RESET, the second
# one at the end of the first step, shifted by the wall clock change.
EXAMPLE_CHECKIN_CPU_STEPS = """9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,1000,Dcpu=100:200
9,h,0,Dpst=1,2,3,4,5,6,SubsystemPowerState subsystem_0 name=AoC-A32
9,h,500,+r
9,h,0:TIME:1732816500000
9,h,2000,Dcpu=300:400
9,h,0,Dpst=10,20,30,40,50,60
"""


class AndroidDumpstate(TestSuite):

  def test_dumpstate_trivial_trace(self):
    return DiffTestBlueprint(
        trace=RawText(
            "========================================================\n"
            "== dumpstate: 2021-08-24 23:35:40\n"
            "========================================================\n"
            "\n"
            "Build: crosshatch-userdebug 12 SPB5.210812.002 7671067 dev-keys\n"
            "Build fingerprint: 'google/crosshatch/crosshatch:12/SPB5.210812.002/7671067:userdebug/dev-keys'\n"
        ),
        query="""
        SELECT
          section, service, line
        FROM android_dumpstate
        ORDER BY id
        """,
        out=Csv("""
        "section","service","line"
        "[NULL]","[NULL]","========================================================"
        "[NULL]","[NULL]","== dumpstate: 2021-08-24 23:35:40"
        "[NULL]","[NULL]","========================================================"
        "[NULL]","[NULL]",""
        "[NULL]","[NULL]","Build: crosshatch-userdebug 12 SPB5.210812.002 7671067 dev-keys"
        "[NULL]","[NULL]","Build fingerprint: 'google/crosshatch/crosshatch:12/SPB5.210812.002/7671067:userdebug/dev-keys'"
        """))

  def test_android_dumpstate_standalone_battery_stats_checkin(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN),
        query="""
        SELECT
          name, ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE
          name = 'ScreenState'
          AND type = 'screen_state'
        """,
        out=Csv("""
        "name","ts","value"
        "ScreenState",1732816430344000000,2.000000
        """))

  def test_standalone_battery_stats_checkin_wakelocks(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN),
        query="""
        SELECT
          ts, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE
          track.name = 'WakeLocks'
        ORDER BY
          ts, slice.name
        """,
        out=Csv("""
        "ts","name","dur"
        1732816430354000000,"*telephony-radio*",10000000
        1732816430374000000,"*telephony-radio*",20000000
        1732816430384000000,"*alarm*",20000000
        1732816430414000000,"*telephony-radio*",20000000
        1732816430424000000,"*telephony-radio*",20000000
        """))

  # History events that point past the end of the "hsp" string pool must not
  # read out of bounds.
  def test_standalone_battery_stats_checkin_hsp_out_of_range(self):
    return DiffTestBlueprint(
        trace=RawText("""9,0,i,vers,36,214,AP1A.240305.019.A1,AP2A.240805.005.S4
9,hsp,0,10216,"com.android.chrome"
9,h,0:RESET:TIME:1732816430344
9,h,10,+w=5
9,h,10,-w=5
9,h,10,+Epr=7
"""),
        query="""
        SELECT ts, slice.name, dur
        FROM slice
        ORDER BY ts, slice.name
        """,
        out=Csv("""
        "ts","name","dur"
        1732816430354000000,"",10000000
        1732816430374000000,"+proc=-1:""\",0
        """))

  def test_standalone_battery_stats_crlf(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN_CRLF),
        query="""
        SELECT
          ts, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE
          track.name = 'WakeLocks'
        ORDER BY
          ts, slice.name
        """,
        out=Csv("""
        "ts","name","dur"
        1732816430354000000,"*telephony-radio*",10000000
        1732816430374000000,"*telephony-radio*",20000000
        1732816430384000000,"*alarm*",20000000
        1732816430414000000,"*telephony-radio*",20000000
        1732816430424000000,"*telephony-radio*",20000000
        """))

  def test_dumpstate_battery_stats_crlf(self):
    # A full dumpstate with CRLF line endings: the section markers must still
    # be recognized so that the battery stats section ends and the following
    # section is parsed normally.
    return DiffTestBlueprint(
        trace=RawText(
            ("========================================================\n"
             "== dumpstate: 2021-08-24 23:35:40\n"
             "========================================================\n"
             "------ CHECKIN BATTERYSTATS (/system/bin/dumpsys -T 30000 "
             "batterystats -c) ------\n" + EXAMPLE_CHECKIN +
             "------ 0.4s was the duration of 'CHECKIN BATTERYSTATS' ------\n"
             "------ AFTER ------\n"
             "after line\n").replace("\n", "\r\n")),
        query="""
        SELECT 'wakelocks' AS what, COUNT(*) AS n
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE track.name = 'WakeLocks'
        UNION ALL
        SELECT 'after_lines', COUNT(*)
        FROM android_dumpstate
        WHERE section = 'AFTER'
        """,
        out=Csv("""
        "what","n"
        "wakelocks",5
        "after_lines",1
        """))

  def test_standalone_battery_stats_inline_values(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN_INLINE),
        query="""
        SELECT
          track.name AS track_name, ts, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE
          track.name IN ('battery_stats.job', 'battery_stats.tmpwhitelist')
        ORDER BY
          ts
        """,
        out=Csv("""
        "track_name","ts","name","dur"
        "battery_stats.job",1732816430354000000,"+job=10135:"com.foo/.BarService"",0
        "battery_stats.job",1732816430364000000,"-job=10135:"com.foo/.BarService"",0
        "battery_stats.job",1732816430374000000,"+job=1000:"*alarm*"",0
        "battery_stats.tmpwhitelist",1732816430404000000,"+tmpwhitelist=1000:"broadcast:1000:action.COMPLETED,reason:foo"",0
        """))

  def test_standalone_battery_stats_inline_wakelocks(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN_INLINE),
        query="""
        SELECT
          ts, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE
          track.name = 'WakeLocks'
        ORDER BY
          ts
        """,
        out=Csv("""
        "ts","name","dur"
        1732816430384000000,"GCoreFlp",10000000
        """))

  def test_standalone_battery_stats_inline_escaped_quotes(self):
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,10,+w=u0a287:"lock ""quoted"""
9,h,10,-w=u0a287:"lock ""quoted"""
9,h,10,+Ejb=u0a135:"job ""quoted"",a=b"
'''),
        query="""
        SELECT
          track.name AS track_name, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        ORDER BY ts
        """,
        out=Csv('''
        "track_name","name","dur"
        "WakeLocks","lock "quoted"",10000000
        "battery_stats.job","+job=10135:"job "quoted",a=b"",0
        '''))

  def test_standalone_battery_stats_inline_formatted_uids(self):
    # Formatted uids (UserHandle.formatUid) are converted back to raw uids so
    # that they match the uids of history string pool values.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,10,+Ejb=1000:"plain"
9,h,10,+Ejb=u0a135:"app"
9,h,10,+Ejb=u10a5:"secondary_user_app"
9,h,10,+Ejb=u0i12:"isolated"
9,h,10,+Ejb=u0ai3:"app_zygote_isolated"
9,h,10,+Ejb=u10s1000:"secondary_user_system"
'''),
        query="""
        SELECT
          slice.name
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE track.name = 'battery_stats.job'
        ORDER BY ts
        """,
        out=Csv('''
        "name"
        "+job=1000:"plain""
        "+job=10135:"app""
        "+job=1010005:"secondary_user_app""
        "+job=99012:"isolated""
        "+job=90003:"app_zygote_isolated""
        "+job=1001000:"secondary_user_system""
        '''))

  def test_standalone_battery_stats_wakelock_pool_and_inline(self):
    # A wakelock which begins as a pool value and ends as an inline value
    # (e.g. across a pool overflow) must still produce a single slice.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,hsp,0,10287,"GCoreFlp"
9,h,0:RESET:TIME:1732816430344
9,h,10,+w=0
9,h,10,-w=u0a287:"GCoreFlp"
'''),
        query="""
        SELECT ts, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE track.name = 'WakeLocks'
        """,
        out=Csv("""
        "ts","name","dur"
        1732816430354000000,"GCoreFlp",10000000
        """))

  def test_standalone_battery_stats_unbalanced_quote(self):
    # An unbalanced quote must not swallow the rest of the line.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,10,+Ejb=u0a1:"com.foo,Bl=50
'''),
        query="""
        SELECT name, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE name = 'batt.capacity_pct'
        """,
        out=Csv("""
        "name","value"
        "batt.capacity_pct",50.000000
        """))

  def test_standalone_battery_stats_long_inline_value(self):
    # Long inline values are not truncated in slice names.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,10,+Etw=1000:"''' + "x" * 2000 + '''"
'''),
        query="""
        SELECT LENGTH(slice.name) AS len, SUBSTR(slice.name, -3) AS suffix
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE track.name = 'battery_stats.tmpwhitelist'
        """,
        out=Csv("""
        "len","suffix"
        2021,"xx""
        """))

  def test_standalone_battery_stats_wakeup_reasons(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN_HISTORY_ITEMS),
        query="""
        SELECT
          ts, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE
          track.name = 'battery_stats.wakeup'
        ORDER BY
          ts
        """,
        out=Csv("""
        "ts","name","dur"
        1732816430354000000,"wakeup=0:"474 btpower_hostwake_isr"",0
        1732816430364000000,"wakeup=0:"custom reason"",0
        """))

  def test_standalone_battery_stats_temperature(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN_HISTORY_ITEMS),
        query="""
        SELECT
          name, ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE
          name LIKE 'batt.%'
        ORDER BY
          name
        """,
        out=Csv("""
        "name","ts","value"
        "batt.capacity_pct",1732816430344000000,61.000000
        "batt.charge_uah",1732816430344000000,2688000.000000
        "batt.temperature_c",1732816430344000000,32.500000
        "batt.voltage_uv",1732816430344000000,3950000.000000
        """))

  def test_standalone_battery_stats_state_events(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN_HISTORY_ITEMS),
        query="""
        SELECT
          track.name AS track_name, ts, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        WHERE
          track.name IN (
            'battery_stats.state',
            'battery_stats.display_state_changed'
          )
        ORDER BY
          ts
        """,
        out=Csv("""
        "track_name","ts","name","dur"
        "battery_stats.state",1732816430374000000,"+state=10324:"sensor:0x101001e"",0
        "battery_stats.state",1732816430384000000,"-state=10324:"sensor:0x101001e"",0
        "battery_stats.display_state_changed",1732816430394000000,"+display_state_changed=1000:"*alarm*"",0
        "battery_stats.display_state_changed",1732816430404000000,"-display_state_changed=1000:"*alarm*"",0
        """))

  def test_standalone_battery_stats_wakeup_reason_escaped_quotes(self):
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,10,wr=0:"""reason"""
'''),
        query="""
        SELECT
          track.name AS track_name, slice.name, dur
        FROM slice
        JOIN track ON slice.track_id = track.id
        ORDER BY ts
        """,
        out=Csv('''
        "track_name","name","dur"
        "battery_stats.wakeup","wakeup=0:""reason""",0
        '''))

  def test_standalone_battery_stats_start_shutdown_delta(self):
    # The time delta of START and SHUTDOWN records is accounted for.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,1000:SHUTDOWN
9,h,2000:START
9,h,4000,+r
'''),
        query="""
        SELECT ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE name = 'battery_stats.running'
        """,
        out=Csv("""
        "ts","value"
        1732816437344000000,1.000000
        """))

  def test_standalone_battery_stats_overflow_command(self):
    # Unknown `<delta>:<COMMAND>` records such as *OVERFLOW* don't abort the
    # import and their delta is accounted for.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,1000:*OVERFLOW*
9,h,10,+r
'''),
        query="""
        SELECT ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE name = 'battery_stats.running'
        """,
        out=Csv("""
        "ts","value"
        1732816431354000000,1.000000
        """))

  def test_standalone_battery_stats_cpu_steps(self):
    return DiffTestBlueprint(
        trace=RawText(EXAMPLE_CHECKIN_CPU_STEPS),
        query="""
        SELECT
          name, ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE
          name LIKE 'battery_stats.cpu_%'
          OR name LIKE 'battery_stats.process_%'
        ORDER BY
          name, ts
        """,
        out=Csv("""
        "name","ts","value"
        "battery_stats.cpu_idle_ms",1732816430344000000,60.000000
        "battery_stats.cpu_idle_ms",1732816499500000000,600.000000
        "battery_stats.cpu_iowait_ms",1732816430344000000,30.000000
        "battery_stats.cpu_iowait_ms",1732816499500000000,300.000000
        "battery_stats.cpu_irq_ms",1732816430344000000,40.000000
        "battery_stats.cpu_irq_ms",1732816499500000000,400.000000
        "battery_stats.cpu_softirq_ms",1732816430344000000,50.000000
        "battery_stats.cpu_softirq_ms",1732816499500000000,500.000000
        "battery_stats.cpu_system_ms",1732816430344000000,20.000000
        "battery_stats.cpu_system_ms",1732816499500000000,200.000000
        "battery_stats.cpu_user_ms",1732816430344000000,10.000000
        "battery_stats.cpu_user_ms",1732816499500000000,100.000000
        "battery_stats.process_system_ms",1732816430344000000,2000.000000
        "battery_stats.process_system_ms",1732816499500000000,4000.000000
        "battery_stats.process_user_ms",1732816430344000000,1000.000000
        "battery_stats.process_user_ms",1732816499500000000,3000.000000
        """))

  def test_standalone_battery_stats_cpu_step_start(self):
    # A CPU step starts over at START.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,1000:SHUTDOWN
9,h,2000:START
9,h,4000,Dcpu=1:2
'''),
        query="""
        SELECT ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE name = 'battery_stats.process_user_ms'
        """,
        out=Csv("""
        "ts","value"
        1732816433344000000,10.000000
        """))

  def test_standalone_battery_stats_cpu_step_without_reset(self):
    # Without RESET, START or TIME the first history line is where the first
    # CPU step starts.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,1732816430344,+r
9,h,1000,Dcpu=1:2
9,h,2000,Dcpu=3:4
'''),
        query="""
        SELECT ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE name = 'battery_stats.process_user_ms'
        ORDER BY ts
        """,
        out=Csv("""
        "ts","value"
        1732816430344000000,10.000000
        1732816431344000000,30.000000
        """))

  def test_standalone_battery_stats_cpu_step_time_delta(self):
    # The delta of a wall clock TIME record counts towards the step in
    # progress: the second step starts 5s before the new wall clock time.
    return DiffTestBlueprint(
        trace=RawText('''9,0,i,vers,36,216,BP3A.250905.014,CP1A.260305.018
9,h,0:RESET:TIME:1732816430344
9,h,1000,Dcpu=1:2
9,h,5000:TIME:1732816500000
9,h,0,Dcpu=3:4
'''),
        query="""
        SELECT ts, value
        FROM counter
        JOIN counter_track ON counter.track_id = counter_track.id
        WHERE name = 'battery_stats.process_user_ms'
        ORDER BY ts
        """,
        out=Csv("""
        "ts","value"
        1732816430344000000,10.000000
        1732816495000000000,30.000000
        """))
