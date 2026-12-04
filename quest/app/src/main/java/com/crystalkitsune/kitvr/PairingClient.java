package com.crystalkitsune.kitvr;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.math.BigInteger;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;
import org.bouncycastle.crypto.agreement.srp.SRP6Client;
import org.bouncycastle.crypto.agreement.srp.SRP6StandardGroups;
import org.bouncycastle.crypto.digests.SHA256Digest;

final class PairingClient {
    private static final int PORT = 9947;
    private static final int GROUP_BYTES = 256;
    private static final byte[] CLIENT_LABEL = "KitVR pairing client v1".getBytes(StandardCharsets.UTF_8);
    private static final byte[] KEY_LABEL = "KitVR pairing key v1".getBytes(StandardCharsets.UTF_8);
    private static final byte[] DEVICE_LABEL = "KitVR pairing device v1".getBytes(StandardCharsets.UTF_8);
    private static final byte[] DEVICE_ACK_LABEL = "KitVR pairing device ack v1".getBytes(StandardCharsets.UTF_8);

    private static byte[] mac(byte[] key, byte[] input) throws GeneralSecurityException {
        Mac mac = Mac.getInstance("HmacSHA256");
        mac.init(new SecretKeySpec(key, "HmacSHA256"));
        return mac.doFinal(input);
    }

    private static byte[] unsigned(BigInteger n) {
        byte[] bytes = n.toByteArray();
        return bytes.length > 1 && bytes[0] == 0 ? Arrays.copyOfRange(bytes, 1, bytes.length) : bytes;
    }

    private static byte[] padded(BigInteger n) throws IOException {
        byte[] value = unsigned(n);
        if (value.length > GROUP_BYTES) throw new IOException("Invalid pairing public value");
        byte[] result = new byte[GROUP_BYTES];
        System.arraycopy(value, 0, result, result.length - value.length, value.length);
        return result;
    }

    static String pair(String host, String code, String uuid, String name) throws Exception {
        if (!code.matches("[0-9]{6}")) throw new IllegalArgumentException("Invalid pairing code");
        byte[] uuidBytes = uuid.getBytes(StandardCharsets.UTF_8);
        byte[] nameBytes = name.getBytes(StandardCharsets.UTF_8);
        if (uuidBytes.length != 36 || nameBytes.length == 0 || nameBytes.length > 128) {
            throw new IllegalArgumentException("Invalid device identity");
        }
        try (Socket socket = new Socket()) {
            socket.connect(new InetSocketAddress(host, PORT), 5000);
            socket.setSoTimeout(5000);
            DataInputStream input = new DataInputStream(socket.getInputStream());
            DataOutputStream output = new DataOutputStream(socket.getOutputStream());
            byte[] magic = new byte[4];
            byte[] salt = new byte[16];
            byte[] serverPublic = new byte[GROUP_BYTES];
            input.readFully(magic);
            if (!Arrays.equals(magic, new byte[]{'K', 'V', 'P', '1'})) throw new IOException("Invalid pairing response");
            input.readFully(salt);
            input.readFully(serverPublic);

            SRP6Client client = new SRP6Client();
            client.init(SRP6StandardGroups.rfc5054_2048, new SHA256Digest(), new SecureRandom());
            byte[] clientPublic = padded(client.generateClientCredentials(
                    salt, "KitVR".getBytes(StandardCharsets.UTF_8), code.getBytes(StandardCharsets.UTF_8)));
            byte[] shared = MessageDigest.getInstance("SHA-256").digest(
                    unsigned(client.calculateSecret(new BigInteger(1, serverPublic))));
            byte[] transcript = new byte[CLIENT_LABEL.length + salt.length + clientPublic.length + serverPublic.length];
            int offset = 0;
            for (byte[] part : new byte[][]{CLIENT_LABEL, salt, clientPublic, serverPublic}) {
                System.arraycopy(part, 0, transcript, offset, part.length);
                offset += part.length;
            }
            output.write(clientPublic);
            output.write(mac(shared, transcript));
            output.flush();
            byte[] ciphertext = new byte[48];
            input.readFully(ciphertext);
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.DECRYPT_MODE, new SecretKeySpec(mac(shared, KEY_LABEL), "AES"),
                    new GCMParameterSpec(128, new byte[12]));
            cipher.updateAAD(transcript);
            byte[] key = cipher.doFinal(ciphertext);
            if (key.length != 32) throw new GeneralSecurityException("Invalid pairing key");
            int marker = input.read();
            if (marker != -1) {
                byte[] rest = new byte[3];
                input.readFully(rest);
                if (marker != 'K' || !Arrays.equals(rest, new byte[]{'V', 'D', '1'})) {
                    throw new IOException("Invalid device registration response");
                }
                byte[] identity = new byte[uuidBytes.length + nameBytes.length];
                System.arraycopy(uuidBytes, 0, identity, 0, uuidBytes.length);
                System.arraycopy(nameBytes, 0, identity, uuidBytes.length, nameBytes.length);
                Cipher deviceCipher = Cipher.getInstance("AES/GCM/NoPadding");
                deviceCipher.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(mac(shared, DEVICE_LABEL), "AES"),
                        new GCMParameterSpec(128, new byte[12]));
                deviceCipher.updateAAD(transcript);
                byte[] encrypted = deviceCipher.doFinal(identity);
                output.writeShort(encrypted.length);
                output.write(encrypted);
                output.flush();
                byte[] ack = new byte[32];
                input.readFully(ack);
                byte[] ackInput = new byte[DEVICE_ACK_LABEL.length + encrypted.length];
                System.arraycopy(DEVICE_ACK_LABEL, 0, ackInput, 0, DEVICE_ACK_LABEL.length);
                System.arraycopy(encrypted, 0, ackInput, DEVICE_ACK_LABEL.length, encrypted.length);
                if (!MessageDigest.isEqual(ack, mac(shared, ackInput))) {
                    throw new GeneralSecurityException("Invalid device registration confirmation");
                }
            }
            StringBuilder hex = new StringBuilder(64);
            for (byte value : key) hex.append(String.format(java.util.Locale.ROOT, "%02x", value & 0xff));
            return hex.toString();
        }
    }
}
