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
        after(item) { this.next = item; },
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
    send(body) {
        uploads.push(body);
        this.upload.onprogress({lengthComputable:true,loaded:2,total:4});
        this.status = 200;
        if (action === 'cancel') get('#booksProgress').next.onclick();
        else if (action === 'timeout') this.ontimeout();
        else this.onload();
    }
    abort() { this.onabort(); }
}
const context = vm.createContext({
    document: {
        createElement:element,
        querySelector:get,
        querySelectorAll:q=>q==='#booksFiles input:checked'?selection:[]
    },
    TextEncoder, Blob, XMLHttpRequest:Upload, confirm:()=>true, setTimeout() {},
    fetch:async (url, options={})=>{
        requests.push({url,options});
        return {ok:true,json:async()=>url.startsWith('/api/files')?
            [{name:'<sample>.txt',percent:33,favorite:1,size:42}]:{version:'1.3.0-hink',rollback:true}};
    }
});
vm.runInContext(source.replace('loadStatus();scanWifi();',''),context);
const file = name=>Object.assign(new Blob(['content']),{name});
const submit = {preventDefault() {}};

async function test() {
    await context.uploadFile('books',{files:[file('中文.txt'),file('read.epub')]});
    assert.equal(uploads.length,2);
    const packet=Buffer.from(await uploads[0].arrayBuffer());
    assert.equal(packet.subarray(2,2+packet.readUInt16LE(0)).toString(),'中文.txt');
    const row=get('#booksFiles').children[0];
    assert.equal(row.children[0].children[1],' ★ <sample>.txt');
    assert.match(row.children[1].textContent,/33%/);
    for (action of ['cancel','timeout']) {
        const n=uploads.length;
        await context.uploadFile('books',{files:[file('1.txt'),file('2.txt')]});
        assert.equal(uploads.length,n+1);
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
    get('#firmware').files=[{name:'firmware.bin',size:300}];
    await get('#upgrade').onsubmit(submit);
    assert.equal(requests.at(-1).url,'/api/upgrade');
    assert.equal(requests.at(-1).options.headers['X-Reader-Code'],'123456');
    assert.equal(get('#code').value,'');
    console.log('Web upload queue, cancellation, timeout, selection, search and upgrade form passed');
}
test().catch(e=>{console.error(e);process.exitCode=1;});
