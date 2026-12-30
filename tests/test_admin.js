// Run with Node 18+ from the repository root. No browser, network or device required.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const html = fs.readFileSync('src/web/admin.html', 'utf8');
const source = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const elements = new Map();
function element() {
    return {
        value: '', dataset: {}, style: {}, children: [], classList: {toggle() {}, add() {}, remove() {}},
        append(...items) { this.children.push(...items); },
        appendChild(item) { this.children.push(item); },
        after(...items) { this.next = items.at(-1); },
        querySelector() { return this.fill ||= element(); },
        remove() { this.removed = true; }
    };
}
function get(id) {
    if (!elements.has(id)) elements.set(id, element());
    return elements.get(id);
}
const requests = [], uploads = [], selection = [];
let action = 'ok';
class Upload {
    upload = {};
    open(method, url) { this.url = url; }
    headers = {};
    setRequestHeader(key,value) { this.headers[key]=value; }
    async send(body) {
        assert.equal(this.headers['X-Reader-Session'],'session-token');
        const range=this.headers['X-Book-Range'].split(',');
        const size=Number(range[0]), offset=Number(range[2]);
        this.status=200;
        const head=new Uint8Array(await body.slice(0,2).arrayBuffer());
        if (body.size===2+head[0]+256*head[1]) {
            this.responseText=JSON.stringify({offset:0,exists:0,published:0});
            return this.onload();
        }
        uploads.push(body);
        this.responseText=JSON.stringify({offset:Math.min(size,offset+524288),published:offset+524288>=size});
        this.upload.onprogress({lengthComputable:true,loaded:2,total:4});
        if (action === 'cancel') get('#booksProgress').next.onclick();
        else if (action === 'timeout') this.ontimeout();
        else this.onload();
    }
    abort() { this.onabort(); }
}
const context = vm.createContext({
    document: {
        body:element(),createElement:element,
        querySelector:get,
        querySelectorAll:q=>q==='#booksFiles input:checked'?selection:[]
    },
    TextEncoder, Blob, URLSearchParams, XMLHttpRequest:Upload, confirm:()=>true, setTimeout(f,ms){if(ms<=1500)f()},
    fetch:async (url, options={})=>{
        requests.push({url,options});
        if(action==='expired')return {ok:false,status:401,text:async()=>'login required'};
        return {ok:true,json:async()=>url==='/api/login'?{token:'session-token',provisioning:true}:
            url==='/api/wifi/scan'?[]:url==='/api/diagnostics'?['RAM','SD']:url.startsWith('/api/files')?
            [{name:'<sample>.txt',percent:33,favorite:1,size:42}]:{version:'1.3.0-hink',rollback:true,power:1}};
    }
});
vm.runInContext(source,context);
const file = name=>Object.assign(new Blob(['content']),{name});
const submit = {preventDefault() {}};

async function test() {
    get('#adminPassword').value='1234567812345678';
    await get('#login').onsubmit(submit);
    assert.equal(requests[0].url,'/api/login');
    assert.equal(requests[1].options.headers['X-Reader-Session'],'session-token');
    await context.loadDiagnostics();
    assert.equal(get('#diagnostics').textContent,'RAM\nSD');
    const note={title:'书籍',chapter:'第一章',page:4,offset:200,time:0,excerpt:'原文',text:'测试笔记'};
    assert.match(context.formatNotes([note],true),/## 书籍.*第一章[\s\S]*> 原文[\s\S]*测试笔记/);
    assert.match(context.formatNotes([note],false),/^书籍/);
    assert.equal(await context.fileCrc(new Blob(['123456789']),()=>false),'cbf43926');
    await context.uploadFile('books',{files:[file('中文.txt'),file('read.epub')]});
    assert.equal(uploads.length,2);
    const packet=Buffer.from(await uploads[0].arrayBuffer());
    assert.equal(packet.subarray(2,2+packet.readUInt16LE(0)).toString(),'中文.txt');
    const row=get('#booksFiles').children[0];
    assert.equal(row.children[0].children[1],' ★ <sample>.txt');
    assert.match(row.children[1].textContent,/33%/);
    await context.uploadFile('books',{files:[Object.assign(new Blob([new Uint8Array(1048579)]),{name:'long.txt'})]});
    assert.equal(uploads.length,5);
    for (action of ['cancel','timeout']) {
        const n=uploads.length;
        await context.uploadFile('books',{files:[file('1.txt'),file('2.txt')]});
        assert.equal(uploads.length,n+(action==='timeout'?4:1));
        assert.equal(get('#booksProgress').dataset.busy,undefined);
        assert.equal(get('#booksProgress').next.removed,true);
        assert.match(get('#toast').textContent,action==='cancel'?/已取消/:/超时/);
    }
    for (const name of ['a.txt','b.epub','hidden.txt'])
        selection.push({value:name,closest:()=>({style:{display:name==='hidden.txt'?'none':''}})});
    await context.deleteSelected();
    assert.equal(requests.filter(x=>x.options.method==='DELETE').length,2);
    get('#keyword').value='查找内容';
    await get('#searchForm').onsubmit(submit);
    assert.equal(requests.at(-1).url,'/api/search');
    assert.equal(requests.at(-1).options.body,'查找内容');
    await context.loadVersion();
    assert.match(get('#release').textContent,/1\.3\.0-hink/);
    get('#code').value='123456';
    get('#firmware').files=[{name:'firmware.signed.bin',size:400}];
    await get('#upgrade').onsubmit(submit);
    assert.equal(requests.at(-1).url,'/api/upgrade');
    assert.equal(requests.at(-1).options.headers['X-Reader-Code'],'123456');
    assert.equal(get('#code').value,'');
    action='expired';
    await assert.rejects(context.api('/api/diagnostics'),/login required/);
    assert.equal(vm.runInContext('session',context),'');
    assert.match(get('#loginTip').textContent,/重新登录/);
    console.log('Web login, expiry, diagnostics, notes, upload queue, cancellation, timeout, selection, search and upgrade form passed');
}
test().catch(e=>{console.error(e);process.exitCode=1;});
