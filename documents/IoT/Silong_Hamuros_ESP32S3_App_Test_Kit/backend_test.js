/*
  Silong Hamuros minimal companion TEST backend (Node.js 20+, zero npm dependencies).
  Matches the existing Flutter app's GET /v1/snapshot payload.
  RAM ONLY; NOT production-ready, no historical database or real batch tracking.
  Separate APP_TOKEN and DEVICE_TOKEN. Run behind a trusted LAN for first tests.
*/
'use strict';
const http = require('node:http');
const crypto = require('node:crypto');
const PORT = Number(process.env.PORT || 8787);
const HOST = process.env.HOST || '0.0.0.0';
const APP_TOKEN = process.env.APP_TOKEN;
const DEVICE_TOKEN = process.env.DEVICE_TOKEN;
const ENABLE_BENCH_COMMANDS = process.env.ENABLE_BENCH_COMMANDS === '1';
if (!APP_TOKEN || !DEVICE_TOKEN || APP_TOKEN === DEVICE_TOKEN || APP_TOKEN.length < 16 || DEVICE_TOKEN.length < 16) {
  console.error('Set DIFFERENT APP_TOKEN and DEVICE_TOKEN environment variables (16+ characters each).');
  process.exit(1);
}

let lastDevice = {
  id: 'silong-esp32s3-01', online: false, lastSeen: null, capturedAt: null,
  wet: null, cover: 'unknown', paused: false, fault: 'bench_motor_only',
  weightG: null, weightStable: false, temperatureC: null,
  humidityPct: null, activeBatchId: null, rainRaw: null
};
let lastSeenMs = 0;
const events = [];
const commands = [];
let settings = { farm:'Silong Hamuros Demo', threshold:60.0, advisories:true,
  latitude:13.9411, longitude:121.1631 };
const forecast = {available:false, probability:null, period:null, fetchedAt:null};

const send = (res,status,body) => {
  const buf = Buffer.from(JSON.stringify(body));
  res.writeHead(status,{'Content-Type':'application/json; charset=utf-8','Content-Length':buf.length,'Cache-Control':'no-store'});
  res.end(buf);
};
const eq = (provided, expected) => {
  const a=Buffer.from(provided||''),b=Buffer.from(expected);
  return a.length === b.length && crypto.timingSafeEqual(a,b);
};
const token = req => (req.headers.authorization||'').startsWith('Bearer ')
  ? req.headers.authorization.substring(7) : '';
const parse = req => new Promise((resolve,reject)=>{
  let chunks=[], size=0;
  req.on('data',b=>{size+=b.length;if(size>16384){reject(new Error('Body too large'));req.destroy();}else chunks.push(b);});
  req.on('end',()=>{try{resolve(JSON.parse(Buffer.concat(chunks).toString('utf8')||'{}'));}catch(e){reject(e)}});
  req.on('error',reject);
});
const numberOrNull=(v,min,max)=> (v===null||v===undefined) ? null
  : (typeof v==='number' && Number.isFinite(v) && v>=min && v<=max) ? v : null;
const uuid=()=>crypto.randomBytes(8).toString('hex');

http.createServer(async(req,res)=>{
  const pathname=new URL(req.url,'http://localhost').pathname;
  if(req.method==='GET' && pathname==='/health')return send(res,200,{ok:true,service:'silong-test-backend'});
  const isApp=eq(token(req),APP_TOKEN);
  const isDevice=eq(token(req),DEVICE_TOKEN);
  if(pathname.startsWith('/v1/device/')) {
    if(!isDevice)return send(res,401,{error:'Invalid device token'});
  } else if(pathname.startsWith('/v1/')) {
    if(!isApp)return send(res,401,{error:'Invalid app token'});
  } else return send(res,404,{error:'Not found'});
  try {
    if(req.method==='GET' && pathname==='/v1/snapshot') {
      return send(res,200,{
        device:{...lastDevice,online:lastSeenMs>0 && Date.now()-lastSeenMs<90000},
        batches:[],events:events.slice(-500),commands:commands.slice(-100),settings,forecast
      });
    }
    if(req.method==='PUT' && pathname==='/v1/settings') {
      const data=await parse(req);
      if(typeof data.farm==='string')settings.farm=data.farm.slice(0,120);
      if(typeof data.threshold==='number'&&data.threshold>=0&&data.threshold<=100)settings.threshold=data.threshold;
      if(typeof data.advisories==='boolean')settings.advisories=data.advisories;
      if(typeof data.latitude==='number' && data.latitude>=-90&&data.latitude<=90)settings.latitude=data.latitude;
      if(typeof data.longitude==='number' && data.longitude>=-180&&data.longitude<=180)settings.longitude=data.longitude;
      return send(res,200,{settings});
    }
    if(req.method==='POST' && pathname==='/v1/device/telemetry') {
      const d=await parse(req);
      if(d.wet!==null && d.wet!==undefined && typeof d.wet !== 'boolean')
        return send(res,400,{error:'wet must be boolean or null'});
      const wet=typeof d.wet==='boolean'?d.wet:null;
      const stamp=new Date().toISOString();
      if(lastDevice.wet!==wet && wet!==null) {
        events.push({id:uuid(),type:wet?'rain_detected':'rain_cleared',at:stamp,
          createdAt:stamp,message:wet?'Rain detected':'Rain cleared'});
        if(events.length>500)events.shift();
      }
      lastSeenMs=Date.now();
      lastDevice={...lastDevice,online:true,lastSeen:stamp,capturedAt:stamp,wet,
        temperatureC:numberOrNull(d.temperatureC,-40,100),
        humidityPct:numberOrNull(d.humidityPct,0,100),
        rainRaw:numberOrNull(d.rainRaw,0,4095),
        cover:'unknown', paused:false,
        fault:ENABLE_BENCH_COMMANDS?null:'bench_motor_only'};
      return send(res,200,{ok:true,capturedAt:stamp});
    }
    if(req.method==='POST'&&pathname==='/v1/commands') {
      const d=await parse(req);
      if(!ENABLE_BENCH_COMMANDS)
        return send(res,409,{error:'Remote cover control disabled during initial bench testing. Use serial jogs.'});
      if(!['open','close','stop'].includes(d.action))
        return send(res,409,{error:'Only open, close and stop bench-jog commands are supported.'});
      if(Date.now()-lastSeenMs>90000)return send(res,409,{error:'ESP32 is offline.'});
      if(d.action!=='stop'&&lastDevice.wet!==false)
        return send(res,409,{error:'Rain wet/unknown; movement blocked.'});
      const command={id:uuid(), action:d.action,status:'queued',createdAt:new Date().toISOString()};
      commands.push(command);if(commands.length>100)commands.shift();
      return send(res,200,{command});
    }
    if(req.method==='GET' && pathname==='/v1/device/command') {
      const c=commands.find(c=>c.status==='queued');
      return send(res,200,{command:c||null});
    }
    if(req.method==='POST' && pathname==='/v1/device/command-result') {
      const d=await parse(req);
      const c=commands.find(c=>c.id===d.id);
      if(!c)return send(res,404,{error:'Unknown command ID'});
      if(!['completed','rejected'].includes(d.status))return send(res,400,{error:'Invalid result status'});
      c.status=d.status;c.finishedAt=new Date().toISOString();
      return send(res,200,{command:c});
    }
    return send(res,404,{error:'No matching endpoint'});
  }catch(e){console.error(e);return send(res,400,{error:'Invalid request'});}
}).listen(PORT,HOST,()=>{
  console.log(`Silong Hamuros TEST backend on http://${HOST}:${PORT}`);
  console.log(`App: GET /v1/snapshot | device: POST /v1/device/telemetry`);
  console.log(`Remote bench-jog commands: ${ENABLE_BENCH_COMMANDS?'ENABLED (detached motor only)':'DISABLED'}`);
});
