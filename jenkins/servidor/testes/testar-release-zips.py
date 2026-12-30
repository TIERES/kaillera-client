# Testa o wecamp-release-zips e o wecamp-release-servidor com um archive.org simulado (Linux, como
# root, tudo numa pasta temporaria; ~40 s):
#   sudo python3 -I testar-release-zips.py <pasta servidor/> <wg-camp>/app/archive_org.py
import hashlib,http.server,io,json,os,pwd,re,shutil,socket,subprocess,sys,tempfile,threading,time,urllib.error,urllib.request,zipfile
srvdir,arch=sys.argv[1:3]
T=tempfile.mkdtemp(prefix='wecamp-teste-'); os.chmod(T,0o755); W=T+'/www/arena17'; P=W+'/release'; I=T+'/inst'; S=T+'/staging'; M=W+'/x64.txt'; E=I+'/release-envio.json'
nob=pwd.getpwnam('nobody')
for d in (P,I,S): os.makedirs(d)
for d in (W,P,I): os.chown(d,nob.pw_uid,nob.pw_gid)
fila={};no_ar={};puts=[];modo={'falha':False}
class H(http.server.BaseHTTPRequestHandler):
    def log_message(s,*a):pass
    def do_PUT(s):
        n=s.path.split('/',2)[2]; b=s.rfile.read(int(s.headers['Content-Length']))
        if modo['falha']: s.send_response(503);s.end_headers();s.wfile.write(b'SlowDown');return
        puts.append(n);fila[n]=b;s.send_response(200);s.end_headers()
    def do_GET(s):
        if s.path.startswith('/metadata/'): b=json.dumps({'result':[{'name':n,'md5':hashlib.md5(v).hexdigest(),'size':str(len(v)),'source':'original'} for n,v in no_ar.items()]}).encode()
        else: b=no_ar.get(s.path.split('/',3)[3],b'')
        s.send_response(200 if b else 404);s.end_headers();s.wfile.write(b)
ia=http.server.ThreadingHTTPServer(('127.0.0.1',0),H); u=f'127.0.0.1:{ia.server_port}'; threading.Thread(target=ia.serve_forever,daemon=True).start()
def grava(nome,texto): open(T+'/'+nome,'w').write(texto)
grava('archive_org.py',open(arch).read().replace('HTTPSConnection("s3.us.archive.org"',f'HTTPConnection("{u}"').replace('https://archive.org',f'http://{u}'))
def troca(t,**kv):
    for k,v in kv.items():
        t,n=re.subn(rf'^{k} = .*$',f'{k} = {v!r}',t,flags=re.M); assert n==1,k
    return t.replace('subprocess.run(["logger"','subprocess.run(["true"')
grava('base',troca(open(srvdir+'/wecamp-broadcaster-pacote').read(),STAGING=S,TRAVA=I+'/t.lock',ARCHIVE_ORG=T+'/archive_org.py',DONO='nobody'))
grava('zips',troca(open(srvdir+'/wecamp-release-zips').read(),BASE=T+'/base',PASTA=P,ESTADO=E,MANIFESTO=M))
s=socket.socket();s.bind(('127.0.0.1',0));porta=s.getsockname()[1];s.close()
grava('srv',troca(open(srvdir+'/wecamp-release-servidor').read(),PASTA=P,PORTA=porta,MAXIMO=3))
env=dict(os.environ,ARENA17_IA_ACCESS_KEY='a',ARENA17_IA_SECRET_KEY='b')
N=0
def ok(nome,c,info=''):
    global N
    print(('ok   ' if c else 'FALHA'),nome,'' if c else info,flush=True); N+=not c
def rec(v): r=subprocess.run(['python3',T+'/zips','receber',v],capture_output=True,text=True);return r.returncode,(r.stdout+r.stderr).strip()
def envia():
    r=subprocess.run(['python3',T+'/zips','enviar'],capture_output=True,text=True,env=env,user='nobody',group='nogroup',extra_groups=[]);assert r.returncode==0,r.stderr;return r.stdout.strip()
def est(): return json.load(open(E)) if os.path.exists(E) else {}
def man(p): open(M,'w').write(f'versao\tv\npacote\t{p}\n')
R=lambda n:f'RetroArch-1.16.0.FFW.TIERES.0.{n}'
G='RetroArch-TIERES-Graficos-PC-Moderno.zip'
def z(itens,pre='',enche=0):
    b=io.BytesIO()
    with zipfile.ZipFile(b,'w') as f:
        for n,d in itens.items(): f.writestr(zipfile.ZipInfo(pre+n),d)
        if enche: f.writestr(pre+'x.bin',os.urandom(enche))
    return b.getvalue()
def staging(p,x=b'1',graf=False,enche=0,exe2=None,**m):
    for n in os.listdir(S): os.unlink(S+'/'+n)
    it={'retroarch.exe':b'e'+x,'kailleraclient.dll':b'd'}
    a={p+'.zip':z(it,p+'/',enche),p+'.light.zip':z(dict(it,**({'retroarch.exe':exe2} if exe2 else {})))}
    if graf: a[G]=z({'shader':x})
    for n,b in a.items(): open(S+'/'+n,'wb').write(b)
    d={'pacote':p,'arquivos':[{'nome':n,'md5':hashlib.md5(b).hexdigest(),'bytes':len(b)} for n,b in a.items()]};d.update(m)
    json.dump(d,open(S+'/zips.json','w'));return a
def vazio(): return est()=={} and os.listdir(P)==[] and os.listdir(T+'/www')==['arena17']
def confirma():
    no_ar.update(fila);fila.clear()
man(R(21))
ok('pacote invalido',rec('../x')[0]==2); ok('sem zips.json',rec(R(22))[0]==2)
staging(R(22),pacote=R(23));ok('zips.json de outro pacote',rec(R(22))[0]==2)
staging(R(22),arquivos=[{'nome':'../../etc/x','md5':'0','bytes':1}]);ok('nome fora da lista',rec(R(22))[0]==2)
staging(R(22));open(S+'/'+R(22)+'.zip','ab').write(b'x');ok('md5 errado',rec(R(22))[0]==2)
staging(R(22),exe2=b'outro');r=rec(R(22));ok('exe diferente entre completo e light',r[0]==2 and 'diferentes' in r[1],r)
staging(R(22));os.unlink(S+'/'+R(22)+'.zip');os.symlink('/etc/shadow',S+'/'+R(22)+'.zip');ok('link recusado',rec(R(22))[0]==2)
ok('nada ficou das recusas',vazio())
staging(R(22),b'velho');r=rec(R(22));ok('recebe',r[0]==0 and not os.listdir(S) and os.stat(P+'/'+R(22)).st_uid==nob.pw_uid,r)
envia();ok('sem o atualizador, nada vai ao archive.org',not puts and not est()[R(22)]['publicado'])
a=staging(R(22),b'novo',graf=True,enche=6_000_000);r=rec(R(22));ok('release refeito toma o lugar',r[0]==0 and len(os.listdir(P+'/'+R(22)))==3 and len(est())==1,r)
staging(R(22),b'novo');shutil.copy(P+'/'+R(22)+'/'+G,S)
# servidor de downloads
srv=subprocess.Popen(['python3','-I',T+'/srv'],user='nobody',group='nogroup',extra_groups=[]);time.sleep(1.2)
class NR(urllib.request.HTTPRedirectHandler):
    def redirect_request(s,*a):return None
ab=urllib.request.build_opener(NR)
def pega(c,met='GET',**h):
    try: r=ab.open(urllib.request.Request(f'http://127.0.0.1:{porta}{c}',headers={k.replace('_','-'):v for k,v in h.items()},method=met),timeout=60)
    except urllib.error.HTTPError as e: r=e
    return r.status,dict(r.headers),r.read()
F=f'/{R(22)}/{R(22)}.zip';D=a[R(22)+'.zip']
st,h,b=pega(F,'HEAD');ok('HEAD',st==200 and h['Content-Length']==str(len(D)) and b=='' .encode(),(st,h))
t=time.time();st,h,b=pega(F);d1=time.time()-t;ok('download inteiro em ~2 s (3 MB/s)',b==D and 1.6<d1<3.2,d1)
t=time.time();rs=[];th=[threading.Thread(target=lambda:rs.append(pega(F)[2]==D)) for _ in range(3)];[x.start() for x in th];time.sleep(.5);cheio=pega(F)[0];[x.join() for x in th];d3=time.time()-t
ok('3 juntos dividem o limite (~6 s)',rs==[True]*3 and 5.2<d3<8,(rs,d3));ok('acima do maximo: 503',cheio==503,cheio)
st,h2,b=pega(F,Range='bytes=1000-1999');ok('faixa',st==206 and b==D[1000:2000] and h2['Content-Range']==f'bytes 1000-1999/{len(D)}',st)
ok('retoma do meio',pega(F,Range=f'bytes={len(D)-500}-',If_Range=h['ETag'])[2]==D[-500:]);ok('final',pega(F,Range='bytes=-10')[2]==D[-10:])
ok('If-Range de outro arquivo: tudo',pega(F,'HEAD',Range='bytes=5-',If_Range='"x"')[0]==200);ok('fora do arquivo: 416',pega(F,Range=f'bytes={len(D)}-')[0]==416)
ok('caminhos estranhos: 404',[pega(c)[0] for c in ('/','/../../etc/passwd',f'/{R(22)}/../x64.txt',f'/{R(22)}/{R(23)}.zip','/%2e%2e/x')]==[404]*5)
st,h,_=pega(f'/{R(20)}/{R(20)}.zip');ok('ja saiu daqui: vai ao archive.org',st==302 and h['Location']==f'https://archive.org/download/one-two-iso/{R(20)}.zip',(st,h))
x=socket.create_connection(('127.0.0.1',porta));x.sendall(f'GET {F} HTTP/1.1\r\nHost: a\r\n\r\n'.encode());x.recv(100);x.close();time.sleep(.5)
ok('quem desiste solta a vaga',all(pega(F,Range='bytes=0-9')[0]==206 for _ in range(4)))
# publicado
man(R(22));modo['falha']=True;envia();ok('503 anota o erro',"503" in est()[R(22)]['erro'] and est()[R(22)]['publicado']);modo['falha']=False
t=time.time();envia();dt=time.time()-t;ok('envia os 3, ate 2 MB/s',sorted(puts)==sorted(a) and dt>2.4 and est()[R(22)]['erro']=='',(puts,dt))
envia();ok('nao reenvia enquanto espera',len(puts)==3)
r=rec(R(22));staging(R(22),b'zzz');r=rec(R(22));ok('versao ja publicada: recusa outra',r[0]==2 and 'ja serve' in r[1],r)
no_ar[R(22)+'.light.zip']=fila.pop(R(22)+'.light.zip');envia();ok('falta confirmar: nada excluido',len(os.listdir(P+'/'+R(22)))==3)
# versao nova antes da confirmacao da anterior: as duas terminam, sem o grafico velho voltar
staging(R(23),b'23',graf=True);r=rec(R(23));ok('nova nao tira a que ja esta no ar',r[0]==0 and sorted(est())==[R(22),R(23)],r)
man(R(23));fila.clear();e=est();e[R(22)]['enviados']={};json.dump(e,open(E,'w'));puts.clear();envia()
ok('envia as duas, so o grafico da nova',sorted(puts)==sorted([R(22)+'.zip',R(23)+'.zip',R(23)+'.light.zip',G]),puts)
g23=fila[G];confirma();o=envia();ok('confirmadas: excluidas daqui',vazio() and o.count('confirmado')==2 and no_ar[G]==g23,o)
ok('link antigo segue valendo',pega(F)[0]==302);envia()
srv.terminate();shutil.rmtree(T);print('falhas:',N)
