// 几种服务的目录列表（PROPFIND，Depth: 1）。按各服务的输出格式手写，账号和文件名是编的。
#pragma once

#include <string>
#include <vector>

#include "sync/remote/store.h"

namespace suzu::input::sync::remote::testing {

struct DavSample {
    const char * what;
    Error want;
    std::vector<std::string> names;
    std::string body;
};

inline const std::vector<DavSample> kDavSamples = {
    // OpenList：命名空间前缀为 D，版本由修改时间和大小拼成，目录也带 getlastmodified，不支持的属性放在另一个 404 的 propstat 里
    {"OpenList", Error::None, {"0123456789abcdef-aaaaaaaaaaaaaaaa.szsync", "0123456789abcdef.moved"},
     R"(<?xml version="1.0" encoding="UTF-8"?><D:multistatus xmlns:D="DAV:"><D:response><D:href>/dav/Suzu/</D:href><D:propstat><D:prop><D:resourcetype><D:collection xmlns:D="DAV:"/></D:resourcetype><D:displayname>Suzu</D:displayname><D:getlastmodified>Mon, 28 Dec 2026 02:11:09 GMT</D:getlastmodified></D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat><D:propstat><D:prop><D:getetag></D:getetag><D:getcontentlength></D:getcontentlength></D:prop><D:status>HTTP/1.1 404 Not Found</D:status></D:propstat></D:response><D:response><D:href>/dav/Suzu/0123456789abcdef-aaaaaaaaaaaaaaaa.szsync</D:href><D:propstat><D:prop><D:resourcetype></D:resourcetype><D:displayname>0123456789abcdef-aaaaaaaaaaaaaaaa.szsync</D:displayname><D:getcontentlength>378112</D:getcontentlength><D:getlastmodified>Mon, 28 Dec 2026 02:11:09 GMT</D:getlastmodified><D:getetag>"1885463a7c2f40005c500"</D:getetag></D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response><D:response><D:href>/dav/Suzu/0123456789abcdef.moved</D:href><D:propstat><D:prop><D:resourcetype></D:resourcetype><D:getcontentlength>120</D:getcontentlength><D:getetag>"1885463a7c2f400078"</D:getetag></D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response></D:multistatus>)"},
    // 坚果云：前缀为 d，声明了第二个命名空间，href 里的中文目录名经过编码，没有末尾换行
    {"坚果云", Error::None, {"0123456789abcdef-bbbbbbbbbbbbbbbb.szsync", "notes.txt"},
     R"(<?xml version="1.0" encoding="UTF-8" standalone="no"?><d:multistatus xmlns:d="DAV:" xmlns:s="http://ns.jianguoyun.com"><d:response><d:href>/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/Suzu/</d:href><d:propstat><d:prop><d:getcontenttype>httpd/unix-directory</d:getcontenttype><d:displayname>Suzu</d:displayname><d:owner>someone@example.com</d:owner><d:getcontentlength>0</d:getcontentlength><d:resourcetype><d:collection/></d:resourcetype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response><d:response><d:href>/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/Suzu/0123456789abcdef-bbbbbbbbbbbbbbbb.szsync</d:href><d:propstat><d:prop><d:getetag>pLmc_gbUs2t1T5LUMrDzkQ</d:getetag><d:getcontenttype>application/octet-stream</d:getcontenttype><d:displayname>0123456789abcdef-bbbbbbbbbbbbbbbb.szsync</d:displayname><d:getcontentlength>378112</d:getcontentlength><d:getlastmodified>Mon, 28 Dec 2026 02:11:09 GMT</d:getlastmodified><d:resourcetype/></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response><d:response><d:href>/dav/%E6%88%91%E7%9A%84%E5%9D%9A%E6%9E%9C%E4%BA%91/Suzu/notes.txt</d:href><d:propstat><d:prop><d:getlastmodified>Mon, 28 Dec 2026 02:11:09 GMT</d:getlastmodified><d:getcontentlength>12</d:getcontentlength><d:resourcetype/></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)"},
    // Nextcloud：几个命名空间混用，另一个命名空间里也有同名的元素，etag 用实体写引号
    {"Nextcloud", Error::None, {"0123456789abcdef-cccccccccccccccc.szsync"},
     R"(<?xml version="1.0"?>
<d:multistatus xmlns:d="DAV:" xmlns:s="http://sabredav.org/ns" xmlns:oc="http://owncloud.org/ns" xmlns:nc="http://nextcloud.org/ns">
 <d:response>
  <d:href>/remote.php/dav/files/alice/Suzu/</d:href>
  <d:propstat><d:prop><d:getlastmodified>Mon, 28 Dec 2026 02:11:09 GMT</d:getlastmodified><d:resourcetype><d:collection/></d:resourcetype><d:quota-used-bytes>378112</d:quota-used-bytes><d:quota-available-bytes>-3</d:quota-available-bytes><d:getetag>&quot;6770a1b2c3d4e&quot;</d:getetag></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat>
 </d:response>
 <d:response>
  <d:href>/remote.php/dav/files/alice/Suzu/0123456789abcdef-cccccccccccccccc.szsync</d:href>
  <d:propstat><d:prop><oc:href>/elsewhere/fake.bin</oc:href><d:getlastmodified>Mon, 28 Dec 2026 02:11:09 GMT</d:getlastmodified><d:getcontentlength>378112</d:getcontentlength><d:resourcetype/><d:getetag>&quot;84f3b0c5a1de0c2e&quot;</d:getetag><d:getcontenttype>application/octet-stream</d:getcontenttype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat>
  <d:propstat><d:prop><d:quota-used-bytes/><d:quota-available-bytes/></d:prop><d:status>HTTP/1.1 404 Not Found</d:status></d:propstat>
 </d:response>
</d:multistatus>
)"},
    // 少见但合法的写法：属性值里有 >，href 用 CDATA 或字符编号，单引号，标签里换行
    {"少见的写法", Error::None, {"0123456789abcdef-dddddddddddddddd.szsync", "a.bin"},
     R"(<?xml version='1.0'?><!-- <x> --><multistatus xmlns='DAV:' note="a > b"><response><href><![CDATA[/dav/同步/]]></href><propstat><prop><resourcetype
 ><collection /></resourcetype></prop><status>HTTP/1.1 200 OK</status></propstat></response><response><href>/dav/&#x540c;&#27493;/0123456789abcdef-dddddddddddddddd.szsync</href><propstat><prop><getetag>"1"</getetag></prop><status>HTTP/1.1 200 OK</status></propstat></response><response><href><![CDATA[/dav/%E5%90%8C%E6%AD%A5/a.bin]]></href><propstat><prop><getetag>"2"</getetag></prop><status>HTTP/1.1 200 OK</status></propstat></response></multistatus>)"},
    // 带 DTD 的一律拒绝，不展开实体
    {"带 DTD", Error::BadAddress, {},
     R"(<?xml version="1.0"?><!DOCTYPE x [<!ENTITY e SYSTEM "file:///etc/hosts">]><d:multistatus xmlns:d="DAV:"><d:response><d:href>/dav/Suzu/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)"},
};

}  // namespace suzu::input::sync::remote::testing
