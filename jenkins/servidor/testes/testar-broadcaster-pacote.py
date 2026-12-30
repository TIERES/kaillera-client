# Testa o wecamp-broadcaster-pacote com um archive.org simulado (Linux, como root, tudo numa pasta temporaria):
#   sudo python3 -I testar-broadcaster-pacote.py ../wecamp-broadcaster-pacote <wg-camp>/app/archive_org.py
import hashlib,http.server,io,json,os,pwd,re,shutil,sqlite3,subprocess,sys,tempfile,threading,time,zipfile
prog,arch=sys.argv[1:3]
T=tempfile.mkdtemp(prefix='wecamp-teste-'); os.chmod(T,0o755); P=T+'/www/arena17/broadcaster'; I=T+'/inst'; S=T+'/staging'
nob=pwd.getpwnam('nobody')
for d in (P,I,S): os.makedirs(d)
for d in (T+'/www/arena17',P,I): os.chown(d,nob.pw_uid,nob.pw_gid)
fila={};no_ar={};puts=[];cab=[];modo={'falha':False,'durante':None}
class H(http.server.BaseHTTPRequestHandler):
    def log_message(s,*a):pass
    def do_PUT(s):
        n=s.path.split('/',2)[2]; b=s.rfile.read(int(s.headers['Content-Length']))
        if modo['falha']: s.send_response(503);s.end_headers();s.wfile.write(b'SlowDown');return
        if modo['durante']: f=modo['durante'];modo['durante']=None;f()
        puts.append(n);cab.append(s.headers.get('x-archive-queue-derive'));fila[n]=b;s.send_response(200);s.end_headers()
    def do_GET(s):
        if s.path.startswith('/metadata/'):
            b=json.dumps({'result':[{'name':n,'md5':hashlib.md5(v).hexdigest(),'size':str(len(v)),'source':'original'} for n,v in no_ar.items()]}).encode()
        else:
            b=no_ar.get(s.path.split('/',3)[3])
            if b is None: s.send_response(404);s.end_headers();return
        s.send_response(200);s.end_headers();s.wfile.write(b)
srv=http.server.ThreadingHTTPServer(('127.0.0.1',0),H); u=f'127.0.0.1:{srv.server_port}'; threading.Thread(target=srv.serve_forever,daemon=True).start()
a=open(arch).read().replace('HTTPSConnection("s3.us.archive.org"',f'HTTPConnection("{u}"').replace('https://archive.org',f'http://{u}'); open(T+'/archive_org.py','w').write(a)
t=open(prog).read()
for k,v in dict(DB=I+'/a.db',STAGING=S,PASTA=P,PENDENTE=I+'/envio.json',TRAVA=I+'/envio.lock',ARCHIVE_ORG=T+'/archive_org.py',DONO='nobody').items():
    t,n=re.subn(rf'^{k} = .*$',f'{k} = {v!r}',t,flags=re.M); assert n==1,k
t=t.replace('subprocess.run(["systemctl"','subprocess.run(["true"').replace('subprocess.run(["logger"','subprocess.run(["true"'); open(T+'/p','w').write(t)
c=sqlite3.connect(I+'/a.db');c.execute('create table site_settings(key text primary key,value text,updated_at text)');c.commit();c.close();os.chown(I+'/a.db',nob.pw_uid,nob.pw_gid)
env=dict(os.environ,ARENA17_IA_ACCESS_KEY='a',ARENA17_IA_SECRET_KEY='b')
def pub(v): r=subprocess.run(['python3',T+'/p','publicar',v],capture_output=True,text=True);return r.returncode,(r.stdout+r.stderr).strip()
def env1():
    r=subprocess.run(['python3',T+'/p','enviar'],capture_output=True,text=True,env=env,user='nobody',group='nogroup',extra_groups=[]);assert r.returncode==0,r.stderr;return r.stdout.strip()
def site(k='broadcast_package'):
    c=sqlite3.connect(I+'/a.db');r=c.execute('select value from site_settings where key=?',(k,)).fetchone();c.close();return json.loads(r[0]) if r else {}
def man(): return json.load(open(P+'/broadcaster-light.json'))
def lista(): return sorted(os.listdir(P))
def staging(v,x=b'x',**m):
    arqs={'retroarch.exe':b'exe'+x,'kailleraclient.dll':b'dll','agent/agent.ps1':b'ag'}
    def z(pre):
        b=io.BytesIO()
        with zipfile.ZipFile(b,'w') as f:
            for n,d in arqs.items(): f.writestr(zipfile.ZipInfo(pre+n),d)
        return b.getvalue()
    L=z('');C=z('broadcaster/'); nl=f'WE-Camp-Broadcaster-{v}-light.zip'
    j=dict(versao=v,url='https://archive.org/download/one-two-iso/broadcaster/'+nl,md5=hashlib.md5(L).hexdigest(),bytes=len(L),arquivos={n:hashlib.md5(d).hexdigest() for n,d in arqs.items()});j.update(m)
    for n,d in ((nl,L),(f'WE-Camp-Broadcaster-{v}.zip',C),('broadcaster-light.json',json.dumps(j).encode())): open(S+'/'+n,'wb').write(d)
def limpa(): [os.unlink(S+'/'+n) for n in os.listdir(S)]
def confirma(*so):
    for n in list(fila):
        if not so or n in so: no_ar[n]=fila.pop(n)
N=0
def ok(nome,c,info=''):
    global N
    print(('ok   ' if c else 'FALHA'),nome,'' if c else info); N+=not c
B='broadcaster/'; SV='https://we2002.wgs.dev.br/updates/broadcaster/'; AR='https://archive.org/download/'
# recusas
ok('versao invalida',pub('../x')[0]==2); ok('staging vazio',pub('1.0')[0]==2)
staging('1.0',md5='0'*32); ok('md5 errado',pub('1.0')[0]==2 and not lista())
staging('1.0',arquivos={'retroarch.exe':'0'*32}); ok('arquivos diferentes',pub('1.0')[0]==2 and not lista())
staging('1.0');f=S+'/WE-Camp-Broadcaster-1.0.zip';os.unlink(f);os.symlink('/etc/shadow',f);r=pub('1.0');ok('link recusado',r[0]==2 and not lista(),r);limpa()
ok('nada no site apos recusas',site()=={} and not [n for n in os.listdir(T+'/www') if n!='arena17'])
ok('enviar sem nada',env1()=='' and not puts)
# publicar 1.0
staging('1.0');r=pub('1.0');m=man()
ok('publica',r[0]==0 and m['pendente'] and m['url']==SV+'WE-Camp-Broadcaster-1.0-light.zip' and m['completo']['md5']==site()['md5'] and site()['url']==SV+'WE-Camp-Broadcaster-1.0.zip',r)
ok('dono e staging',all(os.stat(P+'/'+n).st_uid==nob.pw_uid for n in lista()) and not os.listdir(S) and os.stat(I+'/a.db').st_uid==nob.pw_uid and len(lista())==3,lista())
staging('1.0');r=pub('1.0');ok('mesma versao = nada muda',r[0]==0 and 'nada mudou' in r[1] and not os.listdir(S),r)
staging('1.0',b'y');r=pub('1.0');ok('mesma versao outro conteudo',r[0]==2,r);limpa()
modo['falha']=True;o=env1();e=json.load(open(I+'/envio.json'));ok('503 anota erro e segue',"503" in e['erro'] and len(lista())==3,o);modo['falha']=False
env1();ok('envia os 3 zips sem derive',puts==[B+'WE-Camp-Broadcaster-1.0-light.zip',B+'WE-Camp-Broadcaster-1.0.zip',B+'broadcaster.zip'] and set(cab)=={'0'},puts)
ok('erro limpo',json.load(open(I+'/envio.json'))['erro']=='')
env1();ok('nao reenvia enquanto espera',len(puts)==3 and len(lista())==3)
confirma(B+'WE-Camp-Broadcaster-1.0-light.zip');env1();ok('manifesto so apos o light',puts[3:]==[B+'broadcaster-light.json'] and man()['pendente'],puts)
ma=json.loads(fila[B+'broadcaster-light.json']);ok('manifesto do archive.org aponta p/ la',ma['url'].endswith('/broadcaster/WE-Camp-Broadcaster-1.0-light.zip') and 'updates' not in json.dumps(ma) and 'pendente' not in ma)
confirma(B+'broadcaster-light.json',B+'WE-Camp-Broadcaster-1.0.zip');env1();ok('falta um: nada excluido',len(lista())==3)
e=json.load(open(I+'/envio.json'));e['enviados'][B+'broadcaster.zip']='2020-01-01T00:00:00+00:00';json.dump(e,open(I+'/envio.json','w'));n=len(puts);env1();ok('reenvia so o vencido',puts[n:]==[B+'broadcaster.zip'],puts[n:])
confirma();o=env1();ok('confirmado: links do archive.org, zips fora',lista()==['broadcaster-light.json'] and 'pendente' not in man() and 'updates' not in json.dumps(man()) and 'updates' not in site()['url'] and not os.path.exists(I+'/envio.json') and 'confirmada' in o,(o,lista()))
# substituicao
staging('2.0',b'2');pub('2.0');env1();staging('3.0',b'3');r=pub('3.0');ok('nova toma o lugar',man()['versao']=='3.0' and lista()==['WE-Camp-Broadcaster-3.0-light.zip','WE-Camp-Broadcaster-3.0.zip','broadcaster-light.json'],r)
staging('4.0',b'4');modo['durante']=lambda:pub('4.0');o=env1();ok('troca no meio do envio',"outra versao" in o and json.load(open(I+'/envio.json'))=={**json.load(open(I+'/envio.json')),'versao':'4.0','enviados':{}},o)
for _ in range(4): env1();confirma()
env1();ok('4.0 termina',man()['versao']=='4.0' and lista()==['broadcaster-light.json'] and hashlib.md5(no_ar[B+'broadcaster.zip']).hexdigest()==site()['md5'])
c=sqlite3.connect(I+'/a.db');c.execute("update site_settings set value=? where key='broadcast_package_upload'",(json.dumps({'state':'sending','version':'m','updated_at':time.strftime('%Y-%m-%dT%H:%M:%S+00:00',time.gmtime())}),));c.commit();c.close()
staging('5.0',b'5');r=pub('5.0');ok('site enviando outro: recusa 3',r[0]==3 and man()['versao']=='4.0',r)
ok('sem pastas temporarias',os.listdir(T+'/www')==['arena17'],os.listdir(T+'/www'))
shutil.rmtree(T);print('falhas:',N)
