// Exercise the whole converter. Only the thermostat and two library imports are replaced.
import {test} from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";

const version = Number(readFileSync(new URL("../hub/mixed/revision.py",import.meta.url),"utf8").match(/REVISION = (\d+)/)[1]);
const ieee = "0x0000000000000001";
const STATUS = 257, CONFIG = 266;

async function loadConverter() {
  let source = readFileSync(new URL("./neostat.mjs",import.meta.url),"utf8");
  const replace = (from,to) => {
    assert.equal(source.split(from).length,2,from);
    source = source.replace(from,() => to);
  };
  replace('import { deviceAddCustomCluster } from "zigbee-herdsman-converters/lib/modernExtend";',
    "const deviceAddCustomCluster = () => ({});");
  // Exposes only describe the interface, so any chain of calls will do.
  replace('import { presets as e, access as a } from "zigbee-herdsman-converters/lib/exposes";',
    "const e = new Proxy({}, {get: () => () => e}), a = {};");
  replace('"DEVICE_ADDRESSES"',JSON.stringify([ieee]));
  source = source.replaceAll("NEO_REVISION",String(version));
  return (await import("data:text/javascript;base64,"+Buffer.from(source).toString("base64"))).default;
}
const converter = await loadConverter();
const command = converter.toZigbee.find(c => c.key.includes("neozigbee_command"));
const request_id = "a".repeat(32);

function device({heating=false, grouping=64}={}) {
  const blocks = [54,49,49,49,25,32,32,32,16,59].map(n => Buffer.alloc(n));
  const zone = blocks[0], config = blocks[9];
  zone[0] = version;
  zone[2] = 16; // Joined to a network
  zone[6] = grouping | Number(heating);
  zone[13] = 21;
  zone[36] = 12;
  config[4] = 7;
  const calls = [], writes = [];
  const fake = {zone, config, blocks, calls, writes, apply: true, onRead: () => {}};
  fake.ep = {async command(cluster, method, {block, offset, data}) {
    assert.equal(cluster,"neoStatDcb");
    calls.push([method,block]);
    const bytes = blocks[block-STATUS];
    if (method === "updateBlock") {
      writes.push([block,offset,data.toString("hex")]);
      if (block === STATUS && offset === 2) assert.ok(data[0] & 16,"Write would make the device leave its network");
      if (fake.apply) data.copy(bytes,offset);
      // The thermostat reports the half-degree differential as zero.
      if (block === CONFIG && offset === 3) bytes[3] &= 127;
    } else await fake.onRead(block);
    return {block, status: 0, data: Buffer.from(bytes)};
  }};
  fake.raw = envelope => command.convertSet(fake.ep,"neozigbee_command",envelope,{device:{ieeeAddr:ieee},state:{}});
  fake.send = (key,value,extra={}) => fake.raw({ieee,key,value,request_id,expires:Date.now()+15000,...extra});
  return fake;
}

test("timer modes are confirmed and every transition is possible", async () => {
  const modes = ["auto","standby","away","override_on","override_off"];
  for (const from of modes) for (const to of modes) {
    const d = device();
    await d.send("timer_mode",from);
    const {state} = await d.send("timer_mode",to);
    assert.equal(state.timer_mode,to,from+" to "+to);
    assert.equal(state.hold_minutes,to.startsWith("override") ? 30 : 0);
    assert.equal(state.neo_receipt,request_id);
    assert.equal(d.zone[2] & 16,16);
  }
});

test("timer overrides set the duration before enabling the hold", async () => {
  const d = device();
  await d.send("timer_mode","override_on");
  assert.deepEqual(d.writes,[[STATUS,7,"001e01"],[STATUS,2,"90"]]);
  d.writes.length = 0;
  await d.send("timer_mode","auto");
  assert.deepEqual(d.writes,[[STATUS,2,"10"]]);
  d.writes.length = 0;
  await d.send("timer_mode","auto");
  assert.deepEqual(d.writes,[]);
});

test("repeating a timer override restarts its thirty minutes", async () => {
  const d = device();
  await d.send("timer_mode","override_off");
  d.zone[8] = 4;
  const {state} = await d.send("timer_mode","override_off");
  assert.equal(state.hold_minutes,30);
});

test("timer output is reported separately from the mode", async () => {
  const d = device();
  assert.equal((await d.send("timer_mode","override_on")).state.timer_output,false);
  d.zone[1] |= 128;
  assert.equal((await d.send("read_programme",null)).state.timer_output,true);
});

test("timer changes are refused without a write when the timer is unavailable", async () => {
  for (const prepare of [
    d => { d.zone[2] = 0; },                   // Not joined
    d => { d.zone[5] = 1; },                   // Powered off
    d => { d.zone[1] = 8; d.zone[10] = 1; },   // On holiday
    d => { d.zone[6] |= 1; },                  // Heating zone
    d => { d.zone[0] = 35; },                  // Stock firmware
  ]) {
    const d = device();
    prepare(d);
    await assert.rejects(d.send("timer_mode","override_on"));
    assert.deepEqual(d.writes,[]);
  }
  for (const value of ["on","",null,true]) {
    const d = device();
    await assert.rejects(d.send("timer_mode",value),/Invalid timer mode/);
    assert.deepEqual(d.calls,[]);
  }
});

test("an ignored write produces no receipt", async () => {
  for (const [heating,key,value] of [[false,"timer_mode","standby"],[true,"frost_temperature",10]]) {
    const d = device({heating});
    d.apply = false;
    await assert.rejects(d.send(key,value),/Write verification failed/);
    assert.equal(d.writes.length,1);
  }
});

test("timer programmes return one row per stored day", async () => {
  for (const [grouping,mode,reads,rows] of [[0,"disabled",[],0],[32,"daily",[262],2],
    [64,"5+2",[262],2],[128,"weekly",[262,263,264,265],7]]) {
    const d = device({grouping});
    d.blocks.slice(5,9).forEach((b,i) => b.forEach((_,j) => { b[j] = i*32+j; }));
    const {state} = await d.send("read_programme",null);
    assert.equal(state.programme_mode,mode);
    assert.deepEqual(d.calls.map(c => c[1]),[STATUS,...reads,STATUS]);
    assert.deepEqual(state.timer_days,Array.from({length:rows},(_,r) => Array.from({length:16},(_,i) => r*16+i)));
    assert.equal(state.neo_receipt,request_id);
    assert.deepEqual(d.writes,[]);
  }
});

test("a programme layout change during a read is rejected", async () => {
  for (const heating of [false,true]) {
    const d = device({heating});
    d.onRead = block => { if (block !== STATUS) d.zone[6] = 128 | Number(heating); };
    await assert.rejects(d.send("read_programme",null),/changed/);
  }
});

test("heating programmes are decoded for every day", async () => {
  const d = device({heating:true});
  Buffer.from("061e94080010110016160012","hex").copy(d.blocks[1],0);
  Buffer.from("070015090010120014170012","hex").copy(d.blocks[1],12);
  const {state} = await d.send("read_programme",null);
  assert.equal(state.schedule_sunday,"06:30/20.5 08:00/16.0 17:00/22.0 22:00/18.0");
  assert.equal(state.schedule_saturday,state.schedule_sunday);
  assert.equal(state.schedule_monday,"07:00/21.0 09:00/16.0 18:00/20.0 23:00/18.0");
  assert.equal(state.schedule_friday,state.schedule_monday);
  assert.equal(state.neo_receipt,request_id);
});

test("misaddressed, malformed and expired requests never reach the thermostat", async () => {
  for (const extra of [
    {ieee:"0x0000000000000002"}, {ieee:undefined},
    {key:"sync_clock",value:"sync"}, {key:"programme_mode",value:"daily"}, {key:"neozigbee_command"},
    {request_id:"a".repeat(31)}, {request_id:"A".repeat(32)}, {request_id:undefined},
    {expires:Date.now()-1}, {expires:Date.now()+60000}, {expires:undefined},
    {expires:String(Date.now()+15000)}, {expires:Date.now()+15000.5},
  ]) {
    const d = device();
    await assert.rejects(d.send("timer_mode","standby",extra),/neoZigbee command/,JSON.stringify(extra));
    assert.deepEqual(d.calls,[]);
  }
  for (const envelope of [null,undefined,"read_programme",{}]) {
    const d = device();
    await assert.rejects(d.raw(envelope),/Invalid neoZigbee command/);
    assert.deepEqual(d.calls,[]);
  }
});

test("a request that expires while queued is not sent", async t => {
  t.mock.timers.enable({apis:["Date"],now:1800000000000});
  const d = device();
  let release, started;
  const reading = new Promise(resolve => { started = resolve; });
  const blocked = new Promise(resolve => { release = resolve; });
  d.onRead = () => { started(); return blocked; };
  const first = d.send("read_programme",null);
  const second = assert.rejects(d.send("timer_mode","standby",{expires:Date.now()+1000}),/Expired/);
  await reading;
  t.mock.timers.setTime(1800000002000);
  release();
  await first;
  await second;
  assert.deepEqual(d.writes,[]);
});

test("heating commands accept the documented limits and confirm each value", async () => {
  for (const [key,values] of Object.entries({
    occupied_heating_setpoint:[5,20.5,30], hold_temperature:[5,20.5,30], hold_minutes:[1,5999,0],
    holiday_minutes:[1,143999,0], setback_mode:["frost","away","normal"], frost_temperature:[17,7],
    adjustment_limit:[10,0], output_delay:[15,0], switching_differential:["0.5","1","2","3"],
    preheat_hours:[5,0],
  })) {
    const d = device({heating:true});
    d.zone[9] = 20;
    d.config.writeUInt32LE(12*3600,54); // Midday, as holidays can't start in the first minute of a day
    for (const value of values) {
      const {state} = await d.send(key,value);
      assert.equal(state[key],value,key);
      assert.equal(state.neo_receipt,request_id);
    }
  }
});

test("heating values outside the documented limits cause no write", async () => {
  for (const [key,values] of Object.entries({
    occupied_heating_setpoint:[4.5,30.5,20.2,"20",null], hold_temperature:[4.5,30.5,"20"],
    hold_minutes:[-1,6000,1.5,"30"], holiday_minutes:[-1,144000,"60"],
    setback_mode:["standby","toString",null], frost_temperature:[6,18,7.5], adjustment_limit:[-1,11],
    output_delay:[-1,16], switching_differential:["4","0",1], preheat_hours:[-1,6],
  })) for (const value of values) {
    const d = device({heating:true});
    d.zone[9] = 20;
    await assert.rejects(d.send(key,value),undefined,key+" "+value);
    assert.deepEqual(d.writes,[],key+" "+value);
  }
});

test("heating commands are refused on a timer", async () => {
  for (const [key,value] of [["occupied_heating_setpoint",20],["setback_mode","away"],["hold_minutes",30],
    ["frost_temperature",10]]) {
    const d = device();
    await assert.rejects(d.send(key,value),/Expected a heating zone/);
    assert.deepEqual(d.writes,[]);
  }
});

test("the target respects setbacks, holidays and the adjustment limit", async () => {
  for (const prepare of [z => { z[1] = 1; }, z => { z[1] = 4; }, z => { z[1] = 8; z[49] = 30; }]) {
    const d = device({heating:true});
    prepare(d.zone);
    await assert.rejects(d.send("occupied_heating_setpoint",20));
    assert.deepEqual(d.writes,[]);
  }
  const d = device({heating:true});
  Buffer.from("060015180010180010180010","hex").copy(d.blocks[1],12); // Weekdays 06:00 at 21 °C
  d.config.set([12,0,1]); // Monday at midday
  d.config[6] = 2;
  d.zone[46] = 1;
  await assert.rejects(d.send("occupied_heating_setpoint",23.5),/adjustment limit/);
  assert.deepEqual(d.writes,[]);
  assert.equal((await d.send("occupied_heating_setpoint",23)).state.occupied_heating_setpoint,23);
});

test("a hold needs a temperature and blocks a setback until cancelled", async () => {
  const d = device({heating:true});
  await assert.rejects(d.send("hold_minutes",30),/Set hold temperature first/);
  await d.send("hold_temperature",19.5);
  await d.send("hold_minutes",30);
  await assert.rejects(d.send("setback_mode","away"),/Clear the timed override/);
  await d.send("hold_minutes",0);
  assert.equal((await d.send("setback_mode","away")).state.setback_mode,"away");
});

test("timer status carries the address, time and output", () => {
  const d = device();
  d.zone[1] = 128;
  const before = Date.now();
  const state = converter.fromZigbee[0].convert(null,{device:{ieeeAddr:ieee},endpoint:d.ep,type:"commandReadResult",
    data:{block:STATUS,status:0,data:d.zone}},() => {});
  assert.equal(state.neo_ieee,ieee);
  assert.ok(state.neo_status_time >= before && state.neo_status_time <= Date.now());
  assert.equal(state.timeclock,true);
  assert.equal(state.timer_mode,"auto");
  assert.equal(state.timer_output,true);
  assert.equal(state.neo_receipt,undefined);
});
