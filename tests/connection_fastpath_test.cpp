#include "Connection.h"
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void check(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
struct Peer {int fd=-1; ~Peer(){if(fd>=0)::close(fd);}};
void direct(){
    EventLoop loop;int fds[2];check(::socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0,fds)==0,"socketpair");
    Peer peer{fds[1]};auto c=std::make_shared<Connection>(&loop,fds[0]);check(c->establish(),"establish");
    int complete=0;c->setWriteCompleteCallback([&](Connection*){++complete;loop.quit();});
    check(c->trySend("hello"),"direct send");check(c->pendingOutputBytes()==0,"no output queue");check(complete==0,"completion must be deferred");
    char b[8];check(::recv(peer.fd,b,sizeof b,0)==5&&std::string(b,5)=="hello","immediate bytes");
    loop.runAfter(1,[&]{loop.quit();});loop.loop();check(complete==1,"completion once");c->forceClose();
    std::cout<<"PASS direct send and deferred completion\n";
}
void partial(){
    EventLoop loop;int fds[2];check(::socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0,fds)==0,"socketpair");
    Peer peer{fds[1]};auto c=std::make_shared<Connection>(&loop,fds[0]);int size=4096;check(::setsockopt(fds[0],SOL_SOCKET,SO_SNDBUF,&size,sizeof size)==0,"sndbuf");check(c->establish(),"establish");
    std::string a(256*1024,'a'),b(4096,'b'),received;bool eof=false;
    check(c->trySend(a),"partial send");check(c->pendingOutputBytes()>0&&c->pendingOutputBytes()<a.size(),"only suffix queued");
    check(c->trySend(b),"append after partial");c->shutdownAfterWrite();
    auto drain=loop.runEvery(.001,[&]{char buf[16384];for(;;){auto n=::recv(peer.fd,buf,sizeof buf,0);if(n>0)received.append(buf,n);else if(n==0){eof=true;loop.quit();break;}else if(errno==EINTR)continue;else break;}});
    loop.runAfter(3,[&]{loop.quit();});loop.loop();loop.cancelTimer(drain);
    check(eof&&received==a+b&&c->drainedClose(),"ordered full transfer and drained close");
    std::cout<<"PASS partial send, queued suffix, ordering and drained close\n";
}
void wouldBlock(){
    EventLoop loop;int fds[2];check(::socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0,fds)==0,"socketpair");
    Peer peer{fds[1]};auto c=std::make_shared<Connection>(&loop,fds[0]);int size=4096;check(::setsockopt(fds[0],SOL_SOCKET,SO_SNDBUF,&size,sizeof size)==0,"sndbuf");check(c->establish(),"establish");
    // Fill the kernel queue outside Connection to force EAGAIN on the fast path.
    std::string fill(4096,'x');for(;;){auto n=::send(fds[0],fill.data(),fill.size(),MSG_NOSIGNAL);if(n>0)continue;if(n<0&&errno==EINTR)continue;check(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK),"expected EAGAIN");break;}
    check(c->trySend("tail"),"queue on EAGAIN");check(c->pendingOutputBytes()==4,"whole suffix queued");c->forceClose();
    std::cout<<"PASS EAGAIN fallback\n";
}
}
int main(){direct();partial();wouldBlock();}
