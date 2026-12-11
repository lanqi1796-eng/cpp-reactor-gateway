#include "HttpResponseParser.h"
#include "HttpRequest.h"
#include <iostream>
#include <stdexcept>
using R=HttpResponseParser::Result;
void expect(bool v,const char* message){if(!v)throw std::runtime_error(message);}
R feed(HttpResponseParser& p,Buffer& b,const std::string& text,size_t step){R result=R::NeedMore;for(size_t i=0;i<text.size();i+=step){b.append(std::string_view(text).substr(i,step));result=p.parse(b);if(result!=R::NeedMore)break;}return result;}
int main(){
 try{
  Buffer b;HttpResponseParser p;
  auto reset=[&]{p.reset();b.retrieveAll();};
  expect(feed(p,b,"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello",1)==R::Complete&&p.body()=="hello","fixed bytewise");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;x=\"test\"\r\nhello\r\n0\r\nX-Trailer: yes\r\n\r\n",1)==R::Complete&&p.body()=="hello","chunked bytewise");
  reset();expect(feed(p,b,"HTTP/1.0 200 OK\r\n\r\nabc",2)==R::NeedMore&&p.onEof()==R::Complete&&p.body()=="abc","EOF framing");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nab",2)==R::NeedMore&&p.onEof()==R::BadResponse,"truncated");
  reset();p.setRequestMethod("HEAD");expect(feed(p,b,"HTTP/1.1 200 OK\r\nContent-Length: 999\r\n\r\n",1)==R::Complete&&p.body().empty()&&p.contentLength()==999,"HEAD");
  reset();expect(feed(p,b,"HTTP/1.1 204 No Content\r\n\r\n",1)==R::Complete,"204");
  reset();expect(feed(p,b,"HTTP/1.1 304 Not Modified\r\nContent-Length: 12\r\n\r\n",1)==R::Complete,"304");
  reset();expect(feed(p,b,"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n",1)==R::Complete&&p.statusCode()==200,"interim");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n",3)==R::BadResponse,"duplicate length");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nContent-Length: 0\r\nTransfer-Encoding: chunked\r\n\r\n",3)==R::BadResponse,"TE CL");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nxNO",2)==R::BadResponse,"chunk CRLF");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nContent-Length: 8388609\r\n\r\n",1)==R::TooLarge,"body cap");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nSet-Cookie: a=1\r\nSet-Cookie: b=2\r\nContent-Length: 0\r\n\r\n",2)==R::Complete&&p.headers().size()==3,"duplicate cookies");
  reset();expect(feed(p,b,"HTTP/1.1 101 Switching Protocols\r\n\r\n",2)==R::UnsupportedEncoding,"101");
  reset();expect(feed(p,b,"HTTP/1.1 200 OK\r\nX: "+std::string(17000,'x'),1024)==R::TooLarge,"header cap");
  HttpRequest q;size_t n=0;using Q=HttpRequest::ParseResult;
  expect(q.parseView("GET /a?x=1 HTTP/1.1\r\nHost: a\r\n\r\n",n)==Q::Complete&&q.getTarget()=="/a?x=1"&&q.getPath()=="/a"&&q.shouldKeepAlive(),"request target");
  expect(q.parseView("GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n",n)==Q::Complete&&q.shouldKeepAlive(),"HTTP/1.0 keepalive");
  expect(q.parseView("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx",n)==Q::BadRequest,"request duplicate CL");
  expect(q.parseView("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\nExpect: 100-continue\r\n\r\n",n)==Q::UnsupportedExpectation,"Expect early rejection");
  expect(q.parseView("GET / HTTP/1.1\r\nHost: a\r\nConnection: host\r\n\r\n",n)==Q::BadRequest,"hop framing");
  std::cout<<"20 parser checks PASS\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
