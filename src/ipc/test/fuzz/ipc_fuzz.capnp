# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

@0xf918ff05f5bf04d1;

using Cxx = import "/capnp/c++.capnp";
$Cxx.namespace("test::fuzz::messages");

using Proxy = import "/mp/proxy.capnp";
$Proxy.include("ipc/test/fuzz/ipc_fuzz.h");
$Proxy.includeTypes("ipc/test/fuzz/ipc_fuzz_types.h");

using Common = import "../../capnp/common.capnp";
using Mining = import "../../capnp/mining.capnp";

interface IpcFuzzInterface $Proxy.wrap("IpcFuzzImplementation") {
    passBlockRef @0 (arg :Common.BlockRef) -> (result :Common.BlockRef);
    passBlock @1 (arg :Data) -> (result :Data);
    passTransaction @2 (arg :Data) -> (result :Data);
    passCreateOptions @3 (arg :Mining.BlockCreateOptions) -> (result :Mining.BlockCreateOptions);
    passWaitOptions @4 (arg :Mining.BlockWaitOptions) -> (result :Mining.BlockWaitOptions);
    passCoinbaseTx @5 (arg :Mining.CoinbaseTx) -> (result :Mining.CoinbaseTx);
    passTransactions @6 (arg :List(Data)) -> (result :List(Data));
    passUniValue @7 (arg :Text) -> (result :Text);
    initThreadMap @8 (threadMap :Proxy.ThreadMap) -> (threadMap :Proxy.ThreadMap);
    callCallback @9 (context :Proxy.Context, callback :IpcFuzzCallback, tx :Data, block :Data) -> ();
    consumeBlock @10 (arg :Data) -> ();
    consumeTransaction @11 (arg :Data) -> ();
    consumeCoinbaseTx @12 (arg :Mining.CoinbaseTx) -> ();
    consumeUniValue @13 (arg :Text) -> ();
    consumeBlockRef @14 (arg :Common.BlockRef) -> ();
}

interface IpcFuzzCallback $Proxy.wrap("IpcFuzzCallback") {
    destroy @0 (context :Proxy.Context) -> ();
    call @1 (context :Proxy.Context, tx :Data, block :Data) -> ();
}
