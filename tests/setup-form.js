// Run the actual inline script from the built application against mock requests.
const fs = require('node:fs'), vm = require('node:vm'), assert = require('node:assert/strict');
const image = fs.readFileSync('outputs/airplay-1.3.0.bin');
const start = image.indexOf('<h2>AirPlay setup</h2>');
assert(start > 0);
const html = image.subarray(start, image.indexOf(0,start)).toString();
const script = html.match(/<script>(.*?)<\/script>/s)[1];
async function check(pairOK, wifiOK) {
  const calls = [];
  const page = {f:{},m:{},b:{},p:{value:'admin test password'},c:{value:'12345678'},
    s:{value:'Test home'},w:{value:'test wifi'},async fetch(url, opts) {
      calls.push([url,opts]);
      return {ok:url==='/pair'?pairOK:wifiOK,text:async()=>'Invalid code'};
    }};
  vm.runInNewContext(script,page);
  await page.f.onsubmit({preventDefault(){}});
  assert.equal(calls[0][0],'/pair');
  assert.equal(calls[0][1].body,'12345678\nadmin test password');
  assert.equal(calls.length,pairOK?2:1);
  if(pairOK){
    assert.equal(calls[1][0],'/connect.json');
    assert.deepEqual(JSON.parse(calls[1][1].body),{ssid:'Test home',pwd:'test wifi'});
    assert.equal(page.p.value+page.c.value+page.w.value,'');
    assert.equal(!!page.f.hidden,wifiOK);
  }
  if(!pairOK||!wifiOK)assert.equal(page.b.disabled,false);
}
Promise.all([check(false,false),check(true,false),check(true,true)])
  .then(()=>console.log('PASS single form, rejected code, network retry, success'));
