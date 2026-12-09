// Test data of tst_reformat (raw strings that moc cannot parse).
#pragma once

#include <QByteArray>

namespace {

const QByteArray kData0 = R"({"b":1.0,"a":[1,2,{}],"s":"x{,}:\"y","e":[],"n":null,"big":12345678901234567890})";
const QByteArray kData1 = R"({
  "b": 1.0,
  "a": [
    1,
    2,
    {}
  ],
  "s": "x{,}:\"y",
  "e": [],
  "n": null,
  "big": 12345678901234567890
}
)";
const QByteArray kData2 = R"({"b":{"z":1,"y":2},"a":0,"ä":3})";
const QByteArray kData3 = R"({"a":0,"b":{"y":2,"z":1},"ä":3})";
const QByteArray kData4 = R"({"a": [1, 2})";
const QByteArray kData5 = R"({"a": "open})";
const QByteArray kData6 = R"(]})";
const QByteArray kData7 = R"({"a":1})";
const QByteArray kData8 = R"(<?xml version="1.0"?><!-- c --><root a="x>y"><item id="1">text &amp; more</item><empty/><![CDATA[<raw>]]><pair></pair></root>)";
const QByteArray kData9 = R"(<?xml version="1.0"?>
<!-- c -->
<root a="x>y">
  <item id="1">text &amp; more</item>
  <empty/>
  <![CDATA[<raw>]]>
  <pair></pair>
</root>
)";
const QByteArray kData10 = R"({"a":1,"b":[true,false]})";
const QByteArray kData11 = R"({"a":1,"b":[true,false]})";
const QByteArray kData12 = R"({"a":1,"b":[true,false]})";
const QByteArray kData13 = R"({"id":1,"name":"Anna","tags":["a","b"],"city":"Ulm"})";
const QByteArray kData14 = R"("added":2,)";

} // namespace
