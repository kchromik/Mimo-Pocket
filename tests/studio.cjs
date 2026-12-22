const {chromium}=require('playwright'),fs=require('fs'),assert=require('node:assert/strict');
const path=require('path'),base=path.join(__dirname,'..');
(async()=>{
const browser=await chromium.launch({executablePath:process.env.CHROMIUM});
try {
 const page=await browser.newPage({viewport:{width:1170,height:810}});
 const errors=[];
 page.on('pageerror',err=>errors.push(err.message));
 page.setDefaultTimeout(4500);
 const clips=Array.from({length:6},(_,i)=>({key:'abc/'+i,id:String(1797850500-i*12000)+'-abc12345',ms:60000+i*3400,createdAt:1797850500-i*12000,tags:i%2?[]:['Idee'],transcribed:true,summarized:false,job:{},preview:['Die finale Abstimmung mit dem Designteam ist für Donnerstag geplant.','Die erste Testaufnahme im neuen Studio.','Den Prototyp morgen ins Büro mitnehmen und den Aufbau dokumentieren.'][i%3]}));
 Object.assign(clips[0],{id:'0000000000-00000001',createdAt:null,importedAt:1797850500});
 let removed=0;
 const config={host:'192.168.1.20',paired:true,whisper:true,autoProcess:true,chatgpt:'missing',obsidianPath:'/Notizen/Mimo Pocket'};
 await page.route('**/*',route=>{
   const url=new URL(route.request().url()),p=url.pathname;
   if(p==='/')return route.fulfill({contentType:'text/html; charset=utf-8',body:fs.readFileSync(path.join(base,'companion/dashboard.html'),'utf8')});
   if(p.startsWith('/fonts/'))return route.fulfill({path:path.join(base,'web',p)});
   const data={'/api/library':{clips,config,device:{online:true},sync:{state:'ready',message:'Aufnahmen sind aktuell.'}},'/api/clip':{...clips[0],transcript:'Ein lokales Transkript.'},'/api/vaults':{vaults:['/Notizen']},'/api/device/output':{volume:50,brightness:50},'/api/device/recordings':{rows:clips,revision:0,device:'abc'}};
   if(p==='/api/device/remove'){removed=route.request().postDataJSON().ids.length;return route.fulfill({json:{removed}})}
   if(p==='/api/configure'){Object.assign(config,route.request().postDataJSON());return route.fulfill({json:{}})}
   if(p==='/api/audio')return route.fulfill({contentType:"audio/wav",body:Buffer.from("UklGRiYAAABXQVZFZm10IBAAAAABAAEAgD4AAAB9AAACABAAZGF0YQIAAAAAAA==","base64")});
   if(!(p in data)) throw Error(p);
   return route.fulfill({json:data[p]});
 });
 await page.goto('http://127.0.0.1:8766/');
 await page.waitForSelector('.memo-card');
 assert((await page.locator('.memo-card').first().innerText()).includes('Importiert'));
 await page.evaluate(()=>document.fonts.ready);
 if(process.env.SHOTS)await page.screenshot({path:'studio.png'});
 await page.click('#settings');
 await page.waitForSelector('#vault-select');
 assert.equal(await page.inputValue('#vault-select'),'/Notizen/Mimo Pocket');
 await page.selectOption('[name=language]','auto');
 await page.click('#save-settings');
 await page.waitForSelector('#settings-dialog',{state:'hidden'});
 assert.equal(config.language,'auto');assert.equal(config.autoSummarize,false);
 await page.click('#open-device');await page.click('#edit-recordings');
 await page.click('#all-device');await page.click('#delete-device');await page.click('#cancel-remove');
 assert.equal(removed,0);
 await page.click('#delete-device');await page.click('#do-remove');
 await page.getByText('6 Aufnahmen vom Gerät gelöscht.').waitFor();
 assert.equal(removed,6);
 await page.click('#close-device');
 assert.equal(await page.locator('.memo-card').count(),6);
 await page.locator('.memo-card summary').first().click();
 await page.locator('.memo-body .text').first().waitFor();
 assert.deepEqual(errors,[]);
 console.log('Desktop UI passed');
}finally{await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1});
