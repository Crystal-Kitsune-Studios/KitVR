package com.crystalkitsune.kitvr;

public final class PairingInterop {
    public static void main(String[] args) throws Exception {
        String actual = PairingClient.pair("127.0.0.1", args[0],
                "0ee47b12-3bac-44e1-bc97-5fb7a9477153", "Quest test");
        if (actual.equals(args[1])) throw new AssertionError("Received shared legacy key");
        System.out.println(actual);
    }
}
