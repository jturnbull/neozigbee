import {test} from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";

const source = readFileSync(new URL("./direct.mjs",import.meta.url),"utf8");
const handle = source.slice(source.indexOf("async function handleHub"),source.indexOf("function stopLink"));
const request = () => ({id:"a".repeat(32),until:Date.now()+6000,command:{block:257}});
function setup(read) {
  const writes = [];
  const handler = new Function("requireThat","status","config","serial","read","heating","update",
    handle+"\nreturn handleHub;")(assert.ok,257,266,(_,fn)=>fn(),read,()=>true,
      (ep,bytes,edit)=>{ writes.push(edit); return bytes; });
  return {handler,writes};
}

test("expired or disconnected requests never reach the thermostat",async()=>{
  let reads=0;
  const {handler}=setup(()=>{reads++;});
  for (const until of [Date.now()-100,Date.now()+30000]) {
    assert.equal((await handler(1,{}, {...request(),until})).error,true);
  }
  assert.equal((await handler(1,{destroyed:true},request())).error,true);
  assert.equal(reads,0);
});

test("disconnect during baseline read prevents a write",async()=>{
  const stream={};
  const {handler,writes}=setup(()=>{stream.destroyed=true;return Buffer.alloc(54);});
  const r=request();
  Object.assign(r.command,{before:"00".repeat(54),target:16.5});
  assert.equal((await handler(1,stream,r)).error,true);
  assert.equal(writes.length,0);
});

test("reads echo the request ID and heartbeats cause no reads",async()=>{
  let reads=0;
  const {handler}=setup(()=>{reads++;return Buffer.alloc(54);});
  const r=request();
  assert.deepEqual(await handler(1,{},r),{id:r.id,block:257,hex:"00".repeat(54)});
  assert.deepEqual(await handler(1,{},{ping:true}),{pong:true});
  assert.equal(reads,1);
});

test("timeclock reads preserve bytes and heating edits are refused", async () => {
  const template = readFileSync(new URL("../../zigbee2mqtt/neostat.mjs", import.meta.url), "utf8");
  const check = template.slice(template.indexOf("function heating("), template.indexOf("function mode("));
  const version = Number(readFileSync(new URL("./revision.py", import.meta.url), "utf8").match(/REVISION = (\d+)/)[1]);
  const heating = new Function("requireThat", "NEO_REVISION", check+"\nreturn heating;")(assert.ok,version);
  const data=Buffer.alloc(54);
  data[0]=version;
  data[36]=12;
  let writes=0;
  const run=new Function("requireThat","status","config","serial","read","heating","update",
    handle+"\nreturn handleHub;")(assert.ok,257,266,(_,fn)=>fn(),()=>data,
    heating,()=>{writes++;return data;});
  const r=request();
  assert.equal((await run(1,{},r)).hex,data.toString("hex"));
  Object.assign(r.command,{before:data.toString("hex"),target:18});
  assert.equal((await run(1,{},r)).error,true);
  assert.equal(writes,0);
  data[0]=39;
  assert.equal((await run(1,{},request())).hex,data.toString("hex"));
  data[0]=38;
  assert.equal((await run(1,{},request())).hex,data.toString("hex"));
  data[0]=37;
  assert.equal((await run(1,{},request())).hex,data.toString("hex"));
  data[0]=35;
  assert.equal((await run(1,{},request())).error,true);
});

// Exercise the actual converter with transport as the only test double.
function device() {
  const template = readFileSync(new URL("../../zigbee2mqtt/neostat.mjs",import.meta.url),"utf8");
  const version = Number(readFileSync(new URL("./revision.py",import.meta.url),"utf8").match(/REVISION = (\d+)/)[1]);
  const base = template.slice(template.indexOf("const days ="),template.indexOf("const statusFields"));
  const run = new Function("NEO_REVISION",base+handle+"\nreturn handleHub;")(version);
  const blocks = [54,49,49,49,25,32,32,32,16,59].map(n=>Buffer.alloc(n));
  const [zone] = blocks;
  zone[0]=version;
  zone[2]=16;
  zone[6]=65;
  zone[36]=12;
  const writes=[];
  const ep = {async command(_,method,{block,offset,data}) {
    const b=blocks[block-257];
    if (method==="updateBlock") {
      writes.push([block,offset,data.toString("hex")]);
      data.copy(b,offset);
    }
    return {block,status:0,data:Buffer.from(b)};
  }};
  function edit(block,offset,hex,before=blocks[block-257].toString("hex")) {
    return run(ep,{}, {...request(),command:{block,offset,hex,before}});
  }
  return {zone,edit,writes,blocks,run:command=>run(ep,{}, {...request(),command})};
}

test("flags preserve relay and pairing state and refuse leave or unprepared activation",async()=>{
  const {zone,edit,writes}=device();
  const before=zone.toString("hex");
  zone[1]=32;
  assert.ok((await edit(257,1,"04",before)).hex);
  assert.equal(zone[1],36);
  for(const [offset,hex] of [[2,"00"],[2,"90"],[1,"0c"],[6,"40"],[7,"010001"]])
    assert.ok((await edit(257,offset,hex)).error);
  assert.deepEqual(writes,[[257,1,"24"]]);
});

test("timer, heating and programme fields use the zone type and period count",async()=>{
  const {zone,edit}=device();
  for(const [offset,hex] of [[7,"020018"],[2,"90"],[7,"020017"],[7,"000012"],[2,"10"],
    [22,"0c22"],[2,"11"],[35,"01"],[45,"05"]]) assert.ok((await edit(257,offset,hex)).hex);
  assert.ok((await edit(258,0,"061e94080010110016160012".repeat(2))).hex);
  assert.ok((await edit(261,0,"00".repeat(25))).error);
  zone[6]=64;
  assert.ok((await edit(257,7,"010001")).hex);
  assert.ok((await edit(257,2,"91")).hex);
  assert.ok((await edit(257,7,"010018")).error);
  assert.ok((await edit(262,0,"060008000c000d001000110013001500".repeat(2))).hex);
  assert.ok((await edit(258,0,"00".repeat(24))).error);
});

test("normal targets respect current units, holds, setback and changed baselines",async()=>{
  const {zone,run}=device();
  zone[2]=144; // An expired hold may leave the flag set with zero minutes.
  zone[35]=1;
  const target=t=>run({block:257,before:zone.toString("hex"),target:t});
  assert.ok((await target(23.5)).hex);
  zone[7]=1;
  assert.ok((await target(21)).error);
  zone[7]=0;
  zone[1]=1;
  assert.ok((await target(21)).error);
  zone[1]=16;
  assert.ok((await target(21)).error);
  assert.ok((await target(70)).hex);
  assert.ok((await run({block:257,before:"00".repeat(54),target:72})).error);
});

test("installer fields and clock use explicit bounds",async()=>{
  const {edit}=device();
  for(const [offset,hex] of [[3,"02"],[4,"0a"],[5,"05"],[6,"05"],[7,"1d"],[8,"03"]])
    assert.ok((await edit(266,offset,hex)).hex);
  for(const [offset,hex] of [[3,"04"],[4,"01"],[7,"ff"],[9,"01"],[54,"00000000"]])
    assert.ok((await edit(266,offset,hex)).error);
  const now=Buffer.alloc(4);
  now.writeUInt32LE(Math.floor(Date.now()/1000)-946684800);
  assert.ok((await edit(266,54,now.toString("hex"))).hex);
});

test("the saved hub image can still send separate heating temperature and duration fields",async()=>{
  const {edit}=device();
  for(const [offset,hex] of [[9,"18"],[7,"0200"],[2,"90"],[9,"17"],[7,"0000"],[2,"10"]])
    assert.ok((await edit(257,offset,hex)).hex);
  assert.ok((await edit(257,9,"00")).error);
  assert.ok((await edit(257,7,"003c")).error);
});

test("only mapped polls consume a clock change, once per device", async () => {
  const {handler} = setup(() => Buffer.alloc(54));
  const device = {ieeeAddr:"a"};
  const stream = {};
  const notify = new Function("links", source.slice(source.indexOf("function clockChanged("),
    source.indexOf("function stopLink("))+"\nreturn clockChanged;")(new Map([["a",{device,stream}]]));
  const poll = {...request(),poll:true};
  notify({ieeeAddr:"a"});
  assert.equal((await handler(1,stream,poll)).clockChanged,undefined);
  notify(device);
  notify(device);
  assert.equal((await handler(1,stream,request())).clockChanged,undefined);
  assert.equal((await handler(1,stream,{...poll,until:0})).error,true);
  assert.equal((await handler(1,stream,poll)).clockChanged,true);
  assert.equal((await handler(1,stream,poll)).clockChanged,undefined);
});
