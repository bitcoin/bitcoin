# Copyright (c) 2023-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

@0xd71b0fc8727fdf83;

using Cxx = import "/capnp/c++.capnp";
$Cxx.namespace("gen");

using Proxy = import "/mp/proxy.capnp";
$Proxy.include("ipc/test/ipc_test.h");
$Proxy.includeTypes("ipc/test/ipc_test_types.h");

using Mining = import "../capnp/mining.capnp";

interface FooInterface $Proxy.wrap("FooImplementation") {
    add @0 (a :Int32, b :Int32) -> (result :Int32);
    passOutPoint @1 (arg :Data) -> (result :Data);
    passUniValue @2 (arg :Text) -> (result :Text);
    passTransaction @3 (arg :Data) -> (result :Data);
    passTransactions @6 (arg :List(Data)) -> (result :List(Data));
    passVectorChar @4 (arg :Data) -> (result :Data);
    passScript @5 (arg :Data) -> (result :Data);
    waitCancel @7 (context :Proxy.Context) -> () $Proxy.extraParam("stop_token") $Cxx.allowCancellation;
    initThreadMap @8 (threadMap: Proxy.ThreadMap) -> (threadMap :Proxy.ThreadMap);
}
