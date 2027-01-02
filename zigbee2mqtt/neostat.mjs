// Personalise with render.py. The fingerprint is restricted to commissioned devices.
import { deviceAddCustomCluster } from "zigbee-herdsman-converters/lib/modernExtend";
import { presets as e, access as a } from "zigbee-herdsman-converters/lib/exposes";

const addresses = "DEVICE_ADDRESSES";
const days = "sunday monday tuesday wednesday thursday friday saturday".split(" ");
const keys = days.map((d) => "schedule_" + d);
const status = 0x101,
  config = 0x10a,
  cluster = "neoStatDcb",
  manufacturerCode = 0x10c4;
const sizes = [54, 49, 49, 49, 25, 32, 32, 32, 16, 59];
const block = { name: "block", type: 0x21 },
  data = { name: "data", type: 0x41 };
const reply = [block, { name: "status", type: 0x20 }, data];
const definition = {
  name: cluster,
  ID: 0xfd05,
  manufacturerCode,
  attributes: {},
  commands: {
    readBlock: { name: "readBlock", ID: 0, response: 0, parameters: [block] },
    updateBlock: {
      name: "updateBlock",
      ID: 1,
      response: 1,
      parameters: [block, { name: "offset", type: 0x20 }, data],
    },
  },
  commandsResponse: Object.fromEntries(
    ["readResult", "updateResult", null, "report"].flatMap((name, ID) =>
      name ? [[name, { name, ID, parameters: reply }]] : [],
    ),
  ),
};
const opts = { profileId: 0xc001, manufacturerCode, disableDefaultResponse: true, disableRecovery: true };
const queues = new WeakMap();
function serial(ep, work) {
  const previous = queues.get(ep) ?? Promise.resolve();
  const next = previous.then(work, work);
  queues.set(ep, next);
  return next;
}
function requireThat(ok, reason) {
  if (!ok) throw new Error(reason);
}
function check(id, response) {
  requireThat(
    response?.block === id &&
      response.status === 0 &&
      sizes[id - status] &&
      response.data?.length === sizes[id - status],
    "Invalid or rejected neoStat block " + id,
  );
  return Buffer.from(response.data);
}
async function read(ep, id) {
  return check(id, await ep.command(cluster, "readBlock", { block: id }, opts));
}
async function update(ep, id, offset, bytes, accept) {
  const result = await ep.command(cluster, "updateBlock", { block: id, offset, data: bytes }, opts);
  const ack = check(id, result);
  const after = await read(ep, id);
  requireThat(accept(ack) && accept(after), "Write verification failed, re-read before continuing");
  return after;
}
const half = (v) => (v === 255 ? null : (v & 127) + (v >> 7) / 2);
const tenths = (b, i) =>
  (b[i] === 255 && b[i + 1] === 255) || Math.abs(b.readInt8(i + 1)) > 9
    ? null
    : (10 * b.readInt8(i) + b.readInt8(i + 1)) / 10;
const groups = { disabled: 0, daily: 32, "5+2": 64, weekly: 128 };
function heating(b, allowFahrenheit = false) {
  requireThat(b[0] === NEO_REVISION && b[36] === 12 && (allowFahrenheit || !(b[1] & 16)), "Unexpected thermostat");
  return Boolean(b[6] & 1);
}
function mode(b, allowFahrenheit = false) {
  requireThat(heating(b, allowFahrenheit), "Expected a heating zone");
  const grouping = Object.keys(groups).find((name) => groups[name] === (b[6] & 224));
  requireThat(grouping, "Unknown grouping");
  return { grouping, count: b[6] & 4 ? 6 : 4 };
}
const setbacks = { normal: 0, frost: 1, away: 4 };
const sensors = ["built_in", "remote_air", "floor", "built_in_and_floor", "remote_air_and_floor"];
const differentials = ["0.5", "1", "2", "3"];
// neoStat V2 feature table, Celsius. Each write is a single field of block 0x10a.
const installer = {
  frost_temperature: [4, 7, 17, "°C"],
  output_delay: [5, 0, 15, "min"],
  adjustment_limit: [6, 0, 10, "°C"],
  floor_limit: [7, 20, 45, "°C"],
  preheat_hours: [8, 0, 5, "h"],
};
function timerState(b) {
  requireThat(!heating(b), "Expected a timer");
  const hold = b[2] & 128 ? b[7] * 60 + b[8] : 0;
  const holiday = b[1] & 8 && (b[10] || b[48] || b[49]);
  const away = Boolean(b[1] & 4), standby = Boolean(b[1] & 1);
  const timer_mode = away || holiday ? (standby ? "standby" : "away")
    : hold ? (b[9] ? "override_on" : "override_off") : standby ? "standby" : "auto";
  return {
    timeclock: true, device_temperature: tenths(b, 11), timer_output: Boolean(b[1] & 128), timer_mode,
    hold_minutes: hold, programme_override: Boolean(b[5] & 8),
    setback_mode: away ? "away" : standby ? "frost" : "normal",
    programme_mode: Object.keys(groups).find(name => groups[name] === (b[6] & 224)),
  };
}

async function setTimerMode(ep, value) {
  const override = value === "override_on" || value === "override_off";
  requireThat(override || ["auto", "away", "standby"].includes(value), "Invalid timer mode");
  const available = b => !heating(b) && (b[2] & 16) && !(b[5] & 1) &&
    !(b[1] & 8 && (b[10] || b[48] || b[49]));
  let current = await read(ep, status);
  requireThat(available(current), "Check network, power and holiday before changing timer");
  const initial = timerState(current);
  if (initial.timer_mode === value && !override && !initial.hold_minutes && !(current[1] & 5)) return initial;
  // Byte 2 also carries the network bit. Never issue a write with it clear.
  const changeHold = async enabled => {
    requireThat(available(current), "Timer unavailable");
    const flags = enabled ? current[2] | 128 : current[2] & ~128;
    if (flags !== current[2])
      current = await update(ep, status, 2, Buffer.from([flags]),
        x => available(x) && !((x[2] ^ flags) & 133));
  };
  if (!override) await changeHold(false);
  const setback = value === "standby" ? 1 : value === "away" ? 4 : 0;
  if ((current[1] & 5) !== setback) {
    const flags = (current[1] & ~5) | setback;
    current = await update(ep, status, 1, Buffer.from([flags]),
      x => available(x) && !((x[1] ^ flags) & 29));
  }
  if (override) {
    const duration = Buffer.from([0, 30, Number(value === "override_on")]);
    current = await update(ep, status, 7, duration,
      x => available(x) && !(x[1] & 5) && x.subarray(7, 10).equals(duration));
    await changeHold(true);
  }
  const state = timerState(current);
  requireThat(state.timer_mode === value, "Timer mode did not take effect");
  return state;
}

async function readProgramme(ep) {
  const b = await read(ep, status);
  if (heating(b)) return refreshProgramme(ep, b);
  const state = timerState(b);
  const rows = [];
  if (state.programme_mode !== "disabled") {
    const count = state.programme_mode === "weekly" ? 4 : 1;
    for (let i = 0; i < count; ++i) {
      const bytes = await read(ep, 262 + i);
      for (let j = 0; j < bytes.length; j += 16) rows.push([...bytes.subarray(j, j + 16)]);
    }
  }
  const after = await read(ep, status);
  requireThat(after[6] === b[6], "Timer layout changed");
  return { ...timerState(after), timer_days: rows };
}

function statusState(b, allowFahrenheit = false) {
  const { grouping, count } = mode(b, allowFahrenheit);
  const selection = sensors[b[35] & 31];
  const primary = tenths(b, 11), secondary = half(b[28]);
  const needsFloor = selection === "built_in_and_floor" || selection === "remote_air_and_floor";
  return {
    local_temperature: primary,
    missing_temperature: !selection ? null : primary === null || (needsFloor && secondary === null),
    occupied_heating_setpoint: tenths(b, 13),
    running_state: b[1] & 32 || b[2] & 2 ? "heat" : "idle",
    programme_mode: grouping,
    periods_per_day: count,
    active_period: b[46],
    firmware_version: b[0],
    hold_minutes: b[2] & 128 ? b[7] * 60 + b[8] : 0,
    hold_temperature: half(b[9]),
    holiday_minutes: b[1] & 8 ? b[10] * 1440 + b[48] * 60 + b[49] : 0,
    setback_mode: b[1] & 4 ? "away" : b[1] & 1 ? "frost" : "normal",
    powered_off: Boolean(b[5] & 1),
    programme_override: Boolean(b[5] & 8),
    sensor_selection: selection ?? null,
    secondary_temperature: secondary,
    previous_low: tenths(b, 31),
    previous_high: tenths(b, 33),
  };
}
// A countdown can change without a status report. Sample the actual remaining
// minutes after the minute boundary. The device reports expiry independently.
const countdowns = new WeakMap();
function stopCountdown(ep) {
  if (!countdowns.has(ep)) return;
  clearTimeout(countdowns.get(ep));
  countdowns.delete(ep);
}
function trackCountdown(ep, state) {
  if (Math.max(state.hold_minutes, state.holiday_minutes) <= 1) {
    stopCountdown(ep);
    return;
  }
  if (countdowns.has(ep)) return;
  const delay = 60000 - ((Date.now() - 10000) % 60000);
  const timer = setTimeout(() => serial(ep, async () => {
    if (countdowns.get(ep) !== timer) return;
    countdowns.delete(ep);
    await read(ep, status);
  }).catch(() => console.warn("neoStat countdown read failed")), delay);
  countdowns.set(ep, timer);
}
function clockState(b) {
  const seconds = b.readUInt32LE(54);
  return {
    device_clock:
      seconds === 0xffffffff
        ? null
        : new Date(Date.UTC(2000, 0, 1) + seconds * 1000).toISOString().slice(0, 19),
    // The v35 serializer truncates the differential to whole degrees.
    switching_differential: differentials[b[3]] ?? null,
    frost_temperature: half(b[4]),
    output_delay: b[5],
    adjustment_limit: b[6],
    floor_limit: half(b[7]),
    minutes_per_degree: b[15],
    preheat_hours: b[8],
  };
}
function rowFor(grouping, d) {
  if (grouping === "daily") return 0;
  if (grouping === "5+2") return Number(d !== 0 && d !== 6);
  if (grouping === "weekly") return d;
  throw new Error("Programmes disabled");
}
const blockFor = (row) => 0x102 + (row >> 1);
const pad = (n) => String(n).padStart(2, "0");
function offsets(row, count) {
  const first = (row % 2) * 12,
    extra = row === 6 ? 19 : 37 + (row % 2) * 6;
  return Array.from({ length: count }, (_, i) => (i < 4 ? first + i * 3 : extra + (i - 4) * 3));
}
function decodeRow(b, row, count) {
  let last = -1;
  const values = [];
  for (const i of offsets(row, count)) {
    const time = b[i] * 60 + b[i + 1],
      t = half(b[i + 2]);
    if (t === null) return null;
    if (b[i] === 24 && b[i + 1] === 0) {
      values.push("--:--/" + t.toFixed(1));
      continue;
    }
    if (b[i] >= 24 || b[i + 1] >= 60 || time <= last) return null;
    last = time;
    values.push(pad(b[i]) + ":" + pad(b[i + 1]) + "/" + t.toFixed(1));
  }
  return values.join(" ");
}
function schedules(info, id, b) {
  const state = {};
  if (info.grouping === "disabled") return Object.fromEntries(keys.map((k) => [k, null]));
  for (const [day, key] of keys.entries()) {
    const row = rowFor(info.grouping, day);
    if (blockFor(row) === id) state[key] = decodeRow(b, row, info.count);
  }
  return state;
}
function encode(value, count) {
  const periods = String(value).trim().split(/\s+/);
  requireThat(periods.length === count, "Expected " + count + " periods");
  let last = -1;
  return periods.map((p) => {
    const m = /^(?:(\d{2}):(\d{2})|--:--)\/(\d{1,2}(?:\.[05])?)$/.exec(p);
    requireThat(m, "Expected HH:MM/temperature");
    const [h, min, t] = m.slice(1).map(Number);
    const unused = m[1] === undefined;
    requireThat(
      (unused || (h < 24 && min < 60 && h * 60 + min > last)) && t >= 5 && t <= 30,
      "Invalid period or temperature",
    );
    if (!unused) last = h * 60 + min;
    return [unused ? 24 : h, unused ? 0 : min, Math.floor(t) + (Number.isInteger(t) ? 0 : 128)];
  });
}
async function programme(ep, info, baseline, changes) {
  // v35 gathers a partial window into a packed prefix. Always start at
  // the first triple of the edited row and include all preceding slots.
  const plans = new Map();
  for (const [day, value] of changes) {
    const row = rowFor(info.grouping, day),
      id = blockFor(row);
    const triples = encode(value, info.count);
    if (!plans.has(id)) {
      const before = await read(ep, id);
      plans.set(id, { before, after: Buffer.from(before), start: before.length, end: 0 });
    }
    const plan = plans.get(id),
      indices = offsets(row, info.count);
    // Compare against the state at command receipt, before reads refresh MQTT.
    // A different day in the same block may legitimately have changed.
    const stored = decodeRow(plan.before, row, info.count);
    requireThat(
      baseline.programme_mode === info.grouping &&
        baseline.periods_per_day === info.count &&
        (baseline[keys[day]] === stored || stored === value),
      "Programme changed before save. Reload the thermostat programme.",
    );
    for (const [j, i] of indices.entries()) plan.after.set(triples[j], i);
    plan.start = Math.min(plan.start, indices[0]);
    plan.end = Math.max(plan.end, indices.at(-1) + 3);
  }
  const state = {};
  for (const [id, { before, after, start, end }] of plans) {
    if (!before.equals(after)) {
      const current = mode(await read(ep, status));
      requireThat(
        current.grouping === info.grouping &&
          current.count === info.count &&
          before.equals(await read(ep, id)),
        "Programme changed during edit",
      );
      // In six-period mode the split tail spans the neighbouring row.
      // Include that row's prefix too or v35 can shift its last slots.
      const first = info.count === 6 ? 0 : start;
      await update(ep, id, first, after.subarray(first, end), (b) => b.equals(after));
    }
    Object.assign(state, schedules(info, id, after));
  }
  return state;
}
function londonSeconds(now) {
  const parts = Object.fromEntries(
    new Intl.DateTimeFormat("en-GB", {
      timeZone: "Europe/London",
      year: "numeric",
      month: "numeric",
      day: "numeric",
      hour: "numeric",
      minute: "numeric",
      second: "numeric",
      hourCycle: "h23",
    })
      .formatToParts(now)
      .map((p) => [p.type, Number(p.value)]),
  );
  return (
    (Date.UTC(parts.year, parts.month - 1, parts.day, parts.hour, parts.minute, parts.second) -
      Date.UTC(2000, 0, 1)) /
    1000
  );
}
const refreshed = new WeakMap();
async function refreshProgramme(ep, current) {
  const info = mode(current);
  latest.set(ep, info);
  let result;
  if (info.grouping === "disabled") {
    result = { ...statusState(current), ...schedules(info) };
  } else {
    const rows = {};
    for (const id of new Set(days.map((_, day) => blockFor(rowFor(info.grouping, day)))))
      Object.assign(rows, schedules(info, id, await read(ep, id)));
    const after = await read(ep, status);
    requireThat(after[6] === current[6], "Programme changed during refresh");
    result = { ...statusState(after), ...rows };
  }
  refreshed.set(ep, { flags: current[6], at: Date.now() });
  return result;
}
function localStatus(ep, b, current, publish) {
  // Reports can resume after missed edits without an announce or a fresh interview.
  const last = refreshed.get(ep);
  // Mark only a device-originated status frame, before any follow-up reads.
  const report = { ...current, status_report_time: Date.now() };
  if (last?.flags === b[6] && report.status_report_time - last.at < 30 * 60 * 1000) return report;
  if (last?.flags !== b[6]) {
    refreshed.delete(ep);
    for (const key of keys) report[key] = null;
  }
  publish(report);
  return serial(ep, async () => refreshProgramme(ep, await read(ep, status)));
}
async function checkAdjustment(ep, b, info, value) {
  const settings = await read(ep, config);
  const limit = settings[6];
  const fahrenheit = Boolean(b[1] & 16);
  requireThat(limit <= (fahrenheit ? 18 : 10), "Invalid adjustment limit");
  if (!limit) return;
  const state = statusState(b, true);
  // heating_week.c starts at 21 °C when there is no scheduled period.
  let centre = fahrenheit ? 70 : 21;
  if (state.hold_minutes) {
    centre = state.hold_temperature;
  } else if (info.grouping !== "disabled") {
    const [hour, minute, day] = settings;
    requireThat(day < 7 && hour < 24 && minute < 60, "Invalid programme clock");
    const blocks = new Map();
    let period = 0;
    // Search backwards, including the same day last week for sparse programmes.
    for (let back = 0; back <= 7 && !period; back++) {
      const row = rowFor(info.grouping, (day + 7 - back) % 7);
      const id = blockFor(row);
      if (!blocks.has(id)) blocks.set(id, await read(ep, id));
      const data = blocks.get(id);
      const slots = offsets(row, info.count);
      let latest = -1;
      for (const [index, i] of slots.entries()) {
        const time = data[i] * 60 + data[i + 1];
        if (data[i] >= 24 || data[i + 1] >= 60 || time <= latest ||
            (!back && time > hour * 60 + minute)) continue;
        latest = time;
        period = index + 1;
        centre = half(data[i + 2]);
      }
    }
    requireThat(period === state.active_period, "Active period changed during adjustment");
  }
  requireThat(centre !== null && state.occupied_heating_setpoint !== null &&
    Math.abs(state.occupied_heating_setpoint - centre) <= limit,
    "Wait for the thermostat to apply the current mode");
  requireThat(Math.abs(value - centre) <= limit,
    "Target outside the thermostat adjustment limit");
  const current = await read(ep, status);
  requireThat([0, 1, 2, 5, 6, 9, 13, 14, 36, 46].every(i => current[i] === b[i]),
    "Thermostat changed during adjustment");
}

async function set(ep, key, value, baseline) {
  const b = await read(ep, status),
    info = mode(b);
  if (keys.includes(key)) return programme(ep, info, baseline, [[keys.indexOf(key), value]]);
  if (key === "programme_mode") {
    requireThat(typeof value === "string" && Object.hasOwn(groups, value), "Invalid programme mode");
    // The same byte selects heating/timer operation and four/six periods.
    const flags = (b[6] & 31) | groups[value];
    let current = b;
    if (flags !== b[6]) {
      requireThat((await read(ep, status))[6] === b[6], "Programme changed during edit");
      current = await update(ep, status, 6, Buffer.from([flags]), (x) => x[6] === flags);
    }
    return refreshProgramme(ep, current);
  }
  if (key === "save_programme") {
    const fields = typeof value === "string" ? value.split("|") : [];
    const [token, grouping, count, day, original, desired] = fields;
    requireThat(fields.length === 6 && /^[0-9a-f]{16}$/.test(token) && days.includes(day)
      && grouping === info.grouping && grouping !== "disabled" && count === String(info.count),
      "Invalid or outdated programme edit");
    const index = days.indexOf(day);
    const expected = { programme_mode: grouping, periods_per_day: info.count, [keys[index]]: original };
    const result = await programme(ep, info, expected, [[index, desired]]);
    result.programme_receipt = [token, grouping, count, day, result[keys[index]]].join("|");
    return result;
  }
  if (key === "refresh_programme") {
    const [token, day] = typeof value === "string" ? value.split(":") : [];
    requireThat(/^[0-9a-f]{16}$/.test(token) && days.includes(day) && value === token + ":" + day,
      "Invalid programme read request");
    const result = await refreshProgramme(ep, b);
    const row = result["schedule_" + day];
    requireThat(row, "No stored programme for this day");
    result.programme_receipt = [token, info.grouping, info.count, day, row].join("|");
    return result;
  }
  if (key === "sync_clock") {
    requireThat(value === "sync", "Expected sync");
    const old = await read(ep, config),
      seconds = londonSeconds(new Date());
    const matches = (x) => Math.abs(x.readUInt32LE(54) - seconds) <= 5;
    if (matches(old)) return clockState(old);
    const bytes = Buffer.alloc(4);
    bytes.writeUInt32LE(seconds);
    const corrected = await update(ep, config, 54, bytes, matches);
    // The wall clock can cross a holiday deadline or a programme boundary.
    return { ...clockState(corrected), ...statusState(await read(ep, status)) };
  }
  if (key === "setback_mode") {
    requireThat(typeof value === "string" && Object.hasOwn(setbacks, value), "Invalid setback mode");
    // A holiday, a hold or local power-off takes priority over both setbacks.
    // Stock keeps enable bits set after expiry. Only a live deadline overrides the programme.
    const available = (x) => {
      const state = statusState(x);
      return !state.holiday_minutes && !state.hold_minutes && !state.powered_off;
    };
    requireThat(available(b), "Clear the timed override or restore local power first");
    if ((b[1] & 5) === setbacks[value]) return statusState(b);
    const fresh = await read(ep, status);
    requireThat(available(fresh) && !((fresh[1] ^ b[1]) & 29), "Mode changed during edit");
    const flags = (fresh[1] & ~5) | setbacks[value];
    return statusState(await update(ep, status, 1, Buffer.from([flags]),
      (x) => available(x) && (x[1] & 29) === (flags & 29)));
  }
  if (key === "sensor_selection") {
    const selection = sensors.indexOf(value);
    requireThat(selection >= 0 && (b[35] & 31) < sensors.length && !(b[35] & 32), "Invalid sensor selection");
    const flags = (b[35] & 192) | selection;
    if (flags === b[35]) return statusState(b);
    requireThat((await read(ep, status))[35] === b[35], "Sensor changed during edit");
    return statusState(await update(ep, status, 35, Buffer.from([flags]), (x) => x[35] === flags));
  }
  if (key === "switching_differential" || Object.hasOwn(installer, key)) {
    let index, encoded;
    if (key === "switching_differential") {
      requireThat(differentials.includes(value), "Invalid switching differential");
      index = 3;
      encoded = value === "0.5" ? 128 : Number(value);
    } else {
      const [offset, min, max] = installer[key];
      requireThat(Number.isInteger(value) && value >= min && value <= max, "Outside installer range");
      index = offset;
      encoded = value;
    }
    const settings = await read(ep, config);
    const matches = (x) => clockState(x)[key] === value;
    if (matches(settings)) return clockState(settings);
    return clockState(await update(ep, config, index, Buffer.from([encoded]), matches));
  }
  const v = Number(value);
  requireThat(typeof value === "number" && Number.isFinite(v), "Expected a number");
  if (key === "hold_minutes" || key === "holiday_minutes") {
    const hold = key === "hold_minutes",
      index = hold ? 2 : 1,
      mask = hold ? 128 : 8;
    requireThat(Number.isInteger(v) && v >= 0 && v < (hold ? 6000 : 144000), "Invalid duration");
    // Status byte 2 with the network flag cleared is a leave command.
    requireThat(!hold || b[2] & 16, "Refusing hold change while disconnected");
    if (v && hold) requireThat(half(b[9]) >= 5 && half(b[9]) <= 30, "Set hold temperature first");
    if (v && statusState(b)[key] === v) return statusState(b);
    let current = b;
    if (v) {
      const days = Math.floor(v / 1440);
      const changeDays = !hold && b[10] !== days;
      if (changeDays) {
        // The day editor rounds to the next midnight. During the first
        // minute its remaining time rounds up to an extra complete day.
        const seconds = (await read(ep, config)).readUInt32LE(54);
        requireThat(seconds !== 0xffffffff && seconds % 86400 >= 60,
          "Wait until the thermostat clock is past the first minute of the day");
      }
      if (!hold && b[1] & mask && !statusState(b).holiday_minutes) {
        // An expired enable bit would activate the intermediate day-only expiry.
        current = await update(ep, status, 1, Buffer.from([b[1] & ~mask]), (x) => !(x[1] & mask));
      }
      if (changeDays)
        current = await update(ep, status, 10, Buffer.from([days]), (x) => x[10] === days);
      const offset = hold ? 7 : 48;
      const duration = Buffer.from([Math.floor((hold ? v : v % 1440) / 60), v % 60]);
      current = await update(ep, status, offset, duration, (x) =>
        x.subarray(offset, offset + 2).equals(duration),
      );
    }
    requireThat(!hold || current[2] & 16, "Network state changed");
    const flags = v ? current[index] | mask : current[index] & ~mask;
    if (flags !== current[index]) {
      current = await update(
        ep,
        status,
        index,
        Buffer.from([flags]),
        (x) => (x[index] & mask) === (flags & mask),
      );
    }
    requireThat(statusState(current)[key] === v, "Duration did not take effect");
    return statusState(current);
  }
  return setTemperature(ep, b, info, key, v);
}

async function setTemperature(ep, b, info, key, v) {
  requireThat(key === "occupied_heating_setpoint" || key === "hold_temperature", "Unsupported setting");
  requireThat(v >= 5 && v <= 30 && Number.isInteger(v * 2), "Invalid setpoint");
  if (key === "occupied_heating_setpoint")
    requireThat(!(b[1] & 5) && !statusState(b).holiday_minutes && !(b[5] & 1), "Refusing to change a setback level through the normal target");
  if (statusState(b)[key] === v) return statusState(b);
  if (key === "occupied_heating_setpoint") await checkAdjustment(ep, b, info, v);
  const offset = key === "hold_temperature" ? 9 : 13;
  const bytes = offset === 9 ? [Math.floor(v) + (v % 1 ? 128 : 0)] : [Math.floor(v), v % 1 ? 5 : 0];
  return statusState(await update(ep, status, offset, Buffer.from(bytes), (x) => statusState(x)[key] === v));
}

const statusFields = [
  "local_temperature",
  "occupied_heating_setpoint",
  "running_state",
  "programme_mode",
  "periods_per_day",
  "active_period",
  "firmware_version",
  "hold_minutes",
  "hold_temperature",
  "holiday_minutes",
  "setback_mode",
  "powered_off",
  "programme_override",
  "sensor_selection",
  "missing_temperature",
  "secondary_temperature",
  "previous_low",
  "previous_high",
];
const configFields = ["device_clock", "switching_differential", ...Object.keys(installer), "minutes_per_degree"];
const latest = new WeakMap();
const setters = [
  "setback_mode",
  "programme_mode",
  "occupied_heating_setpoint",
  "hold_temperature",
  "hold_minutes",
  "holiday_minutes",
  "sensor_selection",
  "switching_differential",
  ...Object.keys(installer),
  "sync_clock",
  "refresh_programme",
  "save_programme",
  ...keys,
];
export default {
  fingerprint: [
    {
      ieeeAddr: new RegExp("^(" + addresses.join("|") + ")$", "i"),
      type: "Router",
      manufacturerID: 0x1002,
      endpoints: [
        { ID: 1, profileID: 0xc001, deviceID: 5, inputClusters: [0, 0xfd05], outputClusters: [0x19, 0x704] },
      ],
    },
  ],
  model: "neoStat-V2-standalone",
  vendor: "Heatmiser",
  description: "neoStat heating (vNEO_REVISION)",
  extend: [
    deviceAddCustomCluster(cluster, definition),
    {
      isModernExtend: true,
      onEvent: [
        async (event) => {
          if (event.type === "stop") stopCountdown(event.data.device.getEndpoint(1));
          if (["start", "deviceAnnounce"].includes(event.type)) {
            const ep = event.data.device.getEndpoint(1);
            stopCountdown(ep);
            latest.delete(ep);
            refreshed.delete(ep);
            await serial(ep, async () => {
              const initial = await read(ep, status);
              if (heating(initial)) await refreshProgramme(ep, initial);
              await read(ep, config);
            });
          }
        },
      ],
    },
  ],
  exposes: [
    e
      .climate()
      .withLocalTemperature(a.STATE_GET)
      .withSetpoint("occupied_heating_setpoint", 5, 30, 0.5, a.ALL)
      .withRunningState(["idle", "heat"], a.STATE_GET),
    e.enum("programme_mode", a.ALL, Object.keys(groups)),
    e.numeric("hold_temperature", a.ALL).withUnit("°C").withValueMin(5).withValueMax(30).withValueStep(0.5),
    e.numeric("hold_minutes", a.ALL).withUnit("min").withValueMin(0).withValueMax(5999),
    e.numeric("holiday_minutes", a.ALL).withUnit("min").withValueMin(0).withValueMax(143999),
    e.enum("setback_mode", a.ALL, Object.keys(setbacks)),
    e.binary("powered_off", a.STATE_GET, true, false),
    e.binary("programme_override", a.STATE_GET, true, false)
      .withDescription("The thermostat reports a temporary target change or timed hold"),
    e.binary("missing_temperature", a.STATE_GET, true, false)
      .withDescription("A required primary or floor temperature is missing from the status report")
      .withCategory("diagnostic"),
    e.enum("sensor_selection", a.ALL, sensors).withCategory("config"),
    e.enum("switching_differential", a.ALL, differentials).withDescription("Switching differential in °C").withCategory("config"),
    ...Object.entries(installer).map(([name, [, min, max, unit]]) =>
      e.numeric(name, a.ALL).withUnit(unit).withValueMin(min).withValueMax(max).withValueStep(1).withCategory("config")),
    e.enum("sync_clock", a.SET, ["sync"]),
    e.text("device_clock", a.STATE_GET),
    e.text("programme_receipt", a.STATE).withCategory("diagnostic")
      .withDescription("Last requested programme readback for the editor"),
    ...keys.map((k) => e.text(k, a.ALL)),
    ...[...statusFields.slice(4, 7), ...statusFields.slice(10), ...configFields.slice(1)]
      .filter((k) => !["powered_off", "programme_override", "missing_temperature"].includes(k) && !setters.includes(k))
      .map((k) => e.numeric(k, a.STATE_GET)),
  ],
  fromZigbee: [
    {
      cluster,
      type: ["commandReadResult", "commandReport", "commandUpdateResult"],
      convert(model, msg, publish) {
        const id = msg.data.block;
        const b = check(id, msg.data);
        // MQTT state includes cached fields. Mark only the block actually read.
        const receipt = msg.type === "commandReadResult" ? { read_block: id, read_time: Date.now() } : {};
        if (id === status) {
          const identity = { neo_ieee: msg.device.ieeeAddr, neo_status_time: Date.now() };
          if (!heating(b)) {
            latest.delete(msg.endpoint);
            stopCountdown(msg.endpoint);
            return { ...receipt, ...identity, ...timerState(b) };
          }
          const current = { ...statusState(b), ...identity, timeclock: false };
          latest.set(msg.endpoint, mode(b));
          trackCountdown(msg.endpoint, current);
          if (msg.type === "commandReport") return localStatus(msg.endpoint, b, current, publish);
          const cleared = latest.get(msg.endpoint).grouping === "disabled" ? schedules(latest.get(msg.endpoint)) : {};
          return { ...current, ...cleared, ...receipt };
        }
        if (id === config) return { ...clockState(b), ...receipt };
        if (id >= 258 && id <= 261 && latest.has(msg.endpoint))
          return { ...schedules(latest.get(msg.endpoint), id, b), ...receipt };
      },
    },
  ],
  toZigbee: [
    {
      key: [...new Set([...setters, ...statusFields, ...configFields, "neozigbee_command"])],
      async convertSet(ep, key, value, meta) {
        // A friendly name may have been reassigned since Home Assistant subscribed.
        if (key === "neozigbee_command") {
          requireThat(value?.ieee === meta.device.ieeeAddr &&
            ["timer_mode", "read_programme", "occupied_heating_setpoint", "setback_mode",
             "hold_minutes", "holiday_minutes", "hold_temperature", "adjustment_limit",
             "frost_temperature", "output_delay", "switching_differential", "preheat_hours"].includes(value.key) &&
            /^[a-f0-9]{32}$/.test(value.request_id), "Invalid neoZigbee command");
          return serial(ep, async () => {
            requireThat(Number.isSafeInteger(value.expires) && value.expires > Date.now() &&
              value.expires <= Date.now() + 30000, "Expired neoZigbee command");
            let state;
            if (value.key === "timer_mode") state = await setTimerMode(ep, value.value);
            else if (value.key === "read_programme") state = await readProgramme(ep);
            else state = await set(ep, value.key, value.value, { ...meta.state });
            return { state: { ...state, neo_receipt: value.request_id } };
          });
        }
        const baseline = { ...meta?.state };
        return serial(ep, async () => ({ state: await set(ep, key, value, baseline) }));
      },

      async convertGet(ep, key) {
        await serial(ep, async () => {
          // Wait for the grouping before decoding any row. Responses also reach fromZigbee.
          if (keys.includes(key)) await refreshProgramme(ep, await read(ep, status));
          else await read(ep, configFields.includes(key) ? config : status);
        });
      },
    },
  ],
};
