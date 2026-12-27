import {connect as connectHub} from "node:tls";
import {readFileSync as readLinkFile} from "node:fs";

const directory = "/config/neostat/";
const links = new Map();

async function handleHub(ep, stream, request) {
  if (request.ping === true) return {pong:true};
  const {id, until, command} = request;
  const {block} = command;
  requireThat(/^[a-f0-9]{32}$/.test(id) && Number.isInteger(until) &&
    Number.isInteger(block) && block >= status && block <= config, "Invalid hub request");
  function current() {
    const left = until - Date.now();
    requireThat(!stream.destroyed && left > 0 && left <= 8000, "Expired hub request");
  }
  try {
    const bytes = await serial(ep, async () => {
      current();
      const data = await read(ep, block);
      if (block === status) heating(data,true);
      current();
      if (Object.hasOwn(command, "target")) {
        requireThat(Object.keys(command).length === 3 && block === status && heating(data,true), "Unexpected edit");
        return writeHubTarget(ep, data, command, current);
      }
      if (Object.hasOwn(command, "offset")) return writeHubField(ep,command,data,current);
      requireThat(Object.keys(command).length === 1, "Unexpected read");
      return data;
    });
    current();
    const reply = {id, block, hex:bytes.toString("hex")};
    // Only a mapped hub poll consumes the notification. Never replay a cached clock.
    if (request.poll === true && block === status && Object.keys(command).length === 1 &&
        stream.clockPending) {
      reply.clockChanged = true;
      stream.clockPending = false;
    }
    return reply;
  } catch {
    return {id, block, error:true};
  }
}

async function writeHubTarget(ep, data, {before, target}, current) {
  requireThat(typeof before === "string" && /^[0-9a-f]{108}$/.test(before), "Invalid baseline");
  const prior = Buffer.from(before, "hex");
  const state = statusState(data, true);
  requireThat([0,1,2,5,6,9,13,14,35,36,46].every(i => prior[i] === data[i]) &&
    (data[2] & 16) && !state.powered_off && !state.missing_temperature && state.sensor_selection &&
    state.setback_mode === "normal" && !state.hold_minutes && !(data[1] & 8) &&
    Number.isFinite(state.occupied_heating_setpoint), "Unavailable or changed zone");
  const [min,max] = data[1] & 16 ? [41,86] : [5,30];
  requireThat(Number.isFinite(target) && target >= min && target <= max &&
    Number.isInteger(target * 2), "Invalid temperature");
  if (target === state.occupied_heating_setpoint) return data;
  await checkAdjustment(ep, data, mode(data,true), target);
  requireThat((await read(ep,status)).equals(data), "Zone changed during adjustment");
  current();
  return update(ep,status,13,Buffer.from([Math.floor(target),target%1 ? 5 : 0]),
    x => tenths(x,13) === target);
}

// A 2218 status word contains live relay and network bits alongside settings.
// Merge only the requested changes into the fresh report, never a cached byte.
function statusEdit(before, data, offset, value) {
  const b = value[0];
  const heat = Boolean(data[6] & 1);
  const fahrenheit = Boolean(data[1] & 16);
  const levelOK = packed => {
    if (!heat) return packed === 0 || packed === 1;
    const t = half(packed);
    return fahrenheit ? t >= 41 && t <= 86 : t >= 5 && t <= 30;
  };
  requireThat((data[2] & 16) && !(data[5] & 1) && before[6] === data[6] &&
    !((before[1] ^ data[1]) & 29), "Status changed or zone unavailable");
  if (offset === 1 || offset === 2) {
    const mask = offset === 1 ? 29 : 129;
    const delta = before[offset] ^ b;
    requireThat(value.length === 1 && !(delta & ~mask) && !(delta & (delta - 1)) &&
      !((before[offset] ^ data[offset]) & mask), "Invalid flag edit");
    if (offset === 2 && delta === 128 && b & 128)
      requireThat((data[7] || data[8]) && levelOK(data[9]) &&
        before.subarray(7,10).equals(data.subarray(7,10)), "Unconfirmed hold");
    if (offset === 1 && delta === 8 && b & 8)
      requireThat(data[10] || data[48] || data[49], "Missing holiday deadline");
    value[0] = (data[offset] & ~delta) | (b & delta);
    return x => !((x[offset] ^ value[0]) & mask) && Boolean(x[2] & 16);
  }
  const valid = (offset === 6 && value.length === 1 && !((b ^ data[6]) & 27) &&
      [0,32,64,128].includes(b & 224) && (heat || (b & 224))) ||
    (offset === 7 && b < 100 && value[1] < 60 &&
      ((value.length === 3 && levelOK(value[2])) || (heat && value.length === 2))) ||
    (offset === 9 && heat && value.length === 1 && levelOK(b)) ||
    (offset === 22 && value.length === 2 && b < 100 && value[1] < 100) ||
    (offset === 35 && value.length === 1 && heat && (b & 63) <= 4 && (b & 192) !== 192) ||
    (offset === 45 && value.length === 1);
  requireThat(valid, "Unsupported status field");
}

function configEdit(data, offset, value, fahrenheit) {
  if (offset === 50 || offset === 54) {
    requireThat(value.length === 4, "Invalid time");
    const seconds = value.readUInt32LE();
    if (offset === 50) {
      const now = data.readUInt32LE(54);
      requireThat(seconds === 0 || (seconds > now && seconds - now < 731 * 86400), "Invalid holiday");
    } else {
      // Device epoch is 2000. Allow local time zones and a moving seconds field.
      requireThat(Math.abs(seconds + 946684800 - Date.now()/1000) < 15*3600, "Implausible clock");
      return x => x.readUInt32LE(54) >= seconds && x.readUInt32LE(54) <= seconds + 6;
    }
    return;
  }
  const limits = fahrenheit ? [[0,6],[44,63],[0,15],[0,18],[68,113],[0,5]]
    : [[0,3],[7,17],[0,15],[0,10],[20,45],[0,5]];
  const range = limits[offset-3];
  requireThat(value.length === 1 && range && value[0] >= range[0] && value[0] <= range[1],
    "Invalid installer field");
}

async function writeHubField(ep, command, data, current) {
  const {block,offset,hex,before} = command;
  requireThat(Object.keys(command).length === 4 && Number.isInteger(offset) && offset >= 0 &&
    typeof hex === "string" && /^(?:[0-9a-f]{2})+$/.test(hex) &&
    typeof before === "string" && before.length === data.length*2 &&
    /^[0-9a-f]+$/.test(before), "Invalid field");
  const previous = Buffer.from(before, "hex");
  const value = Buffer.from(hex, "hex");
  const end = offset + value.length;
  requireThat(end <= data.length && previous.subarray(offset,end).equals(data.subarray(offset,end)) ||
    (block === status && [1,2].includes(offset)) || (block === config && offset === 54),
    "Field changed before save");
  const zone = block === status ? data : await read(ep,status);
  const heat = heating(zone,true);
  let check;
  if (block === status) {
    check = statusEdit(previous,data,offset,value);
  } else if (block === config) {
    check = configEdit(data,offset,value,Boolean(zone[1]&16));
  } else {
    const days = block === 261 || block === 265 ? 1 : 2;
    const length = heat ? (zone[6] & 4 ? data.length : days*12) : days*16;
    requireThat(heat === (block < 262) && offset === 0 && value.length === length &&
      previous.equals(data), "Programme changed before save");
  }
  current();
  return update(ep,block,offset,value,check ?? (x => x.subarray(offset,end).equals(value)));
}

function clockChanged(device) {
  const link = links.get(device.ieeeAddr);
  if (link?.device === device && link.stream) link.stream.clockPending = true;
}

function stopLink(device) {
  const old = links.get(device.ieeeAddr);
  if (old?.device !== device) return;
  links.delete(device.ieeeAddr);
  clearTimeout(old.timer);
  old.stream?.destroy();
}

function startLink(device) {
  const ieee = device?.ieeeAddr;
  if (!addresses.includes(ieee) || links.get(ieee)?.device === device) return;
  const ep = device.getEndpoint(1);
  if (!ep) return;
  if (links.has(ieee)) stopLink(links.get(ieee).device);
  const link = {device};
  links.set(ieee, link);
  function retry() {
    if (links.get(ieee) === link) link.timer = setTimeout(open, 4000);
  }
  function open() {
    if (links.get(ieee) !== link) return;
    try {
      const {host,port} = JSON.parse(readLinkFile(directory+"direct.json","utf8"));
      const stream = link.stream = connectHub({
        host, port, servername:"hub.local", minVersion:"TLSv1.3",
        ca:readLinkFile(directory+"ca.crt"), cert:readLinkFile(directory+"converter.crt"),
        key:readLinkFile(directory+"converter.key"),
      });
      stream.once("close",retry);
      stream.on("error",() => stream.destroy());
      stream.setTimeout(40000,() => stream.destroy());
      stream.once("secureConnect",() => {
        stream.clockPending = true;
        stream.write(JSON.stringify({pilot:ieee,version:1})+"\n");
      });
      let line = "", busy = false;
      stream.setEncoding("utf8");
      stream.on("data", chunk => {
        line += chunk;
        if (busy || line.length > 1024) return stream.destroy();
        if (!line.includes("\n")) return;
        busy = true;
        try {
          const request = JSON.parse(line);
          line = "";
          handleHub(ep,stream,request).then(result => {
            busy = false;
            if (!stream.destroyed) stream.write(JSON.stringify(result)+"\n");
          }).catch(() => stream.destroy());
        } catch {
          stream.destroy();
        }
      });
    } catch {
      retry();
    }
  }
  open();
}
