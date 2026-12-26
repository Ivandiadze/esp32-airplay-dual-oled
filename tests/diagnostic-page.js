const fs=require("fs"),assert=require("node:assert/strict"),vm=require("node:vm");
const body=fs.readFileSync("work/sq1779/components/squeezelite/diagnostic_page.h","utf8");
const html=body.split("\n").map(l=>l.trim()).filter(l=>l.startsWith('"')).map(l=>JSON.parse(l.replace(/;$/,""))).join("");
const elements=Object.fromEntries([...html.matchAll(/id=(\w+)/g)].map(m=>[m[1],{dataset:{}}]));
const urls=[];
let allow=false;
const ctx={AbortSignal,alert:()=>assert.fail(),confirm:()=>allow,setTimeout(){},document:{getElementById:id=>elements[id]},fetch:async(url,opts)=>{
urls.push([url,opts.headers?.['X-OLED']]);return {ok:true,json:async()=>({test_mode:0,version:'1.3.2',pcm_ms:143,tx_error:2,tx_error_at:11050,oled_off_s:0})}}};
vm.runInNewContext(html.split("<script>")[1].split("</script>")[0],ctx);
setImmediate(async()=>{
assert.match(elements.values.textContent,/PCM queue  143 ms/);
assert.match(elements.values.textContent,/I2S errors  2 \(last at 11.05 s\)/);
await elements.tone.onclick();
assert.equal(urls.length,1);
allow=true;
await elements.tone.onclick(); await elements.halt.onclick();await elements.quiet.onclick();
assert.deepEqual(urls.slice(1),["tone","stop","silence"].map(m=>["/audio-test",m]));
console.log("PASS mock panel: status, timing, manual confirmation, stop and silence");
});
