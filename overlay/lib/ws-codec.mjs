export const MAX_WS_BACKPRESSURE = 524288;
const EMPTY_BUF = Buffer.alloc(0);

export function writeWsHeader(buf, opcode, len) {
  buf[0] = 0x80 | (opcode & 0x0f);
  if (len <= 125) {
    buf[1] = len;
    return 2;
  }
  if (len <= 65535) {
    buf[1] = 126;
    buf.writeUInt16BE(len, 2);
    return 4;
  }
  throw new Error("Payload too large");
}

export function encodeWsFrame(opcode, payloadBuf) {
  if (Buffer.isBuffer(payloadBuf)) {
    const len = payloadBuf.length;
    if (len === 0) {
      const frame = Buffer.allocUnsafe(2);
      frame[0] = 0x80 | (opcode & 0x0f);
      frame[1] = 0;
      return frame;
    }
    const hdrLen = len <= 125 ? 2 : 4;
    if (len > 65535) throw new Error("Payload too large");
    const frame = Buffer.allocUnsafe(hdrLen + len);
    writeWsHeader(frame, opcode, len);
    payloadBuf.copy(frame, hdrLen);
    return frame;
  }
  return encodeWsText(String(payloadBuf));
}

export function encodeWsText(text) {
  const s = String(text);
  const byteLen = Buffer.byteLength(s, "utf8");
  const hdrLen = byteLen <= 125 ? 2 : 4;
  if (byteLen > 65535) throw new Error("Payload too large");
  const frame = Buffer.allocUnsafe(hdrLen + byteLen);
  writeWsHeader(frame, 0x1, byteLen);
  frame.write(s, hdrLen, byteLen, "utf8");
  return frame;
}

export function writeWsFrame(set, sock, frame) {
  if (sock.destroyed || !sock.writable || sock.writableLength > MAX_WS_BACKPRESSURE) {
    set.delete(sock);
    if (sock.writableLength > MAX_WS_BACKPRESSURE) {
      try { sock.destroy(); } catch {}
    }
    return false;
  }
  sock.write(frame);
  return true;
}

export function createWsReader(onMessage, onClose) {
  let buf = EMPTY_BUF;
  let fragChunks = [];
  let fragOpcode = 0;
  return {
    push(chunk, sock) {
      buf = buf.length === 0 ? chunk : Buffer.concat([buf, chunk]);
      let readPos = 0;
      const totalLen = buf.length;
      while (totalLen - readPos >= 2) {
        const b0 = buf[readPos];
        const b1 = buf[readPos + 1];
        const fin = (b0 & 0x80) !== 0;
        const opcode = b0 & 0x0f;
        const masked = (b1 & 0x80) !== 0;
        let len = b1 & 0x7f;
        let offset = 2;
        if (len === 126) {
          if (totalLen - readPos < 4) break;
          len = buf.readUInt16BE(readPos + 2);
          offset = 4;
        } else if (len === 127) {
          if (totalLen - readPos < 10) break;
          len = Number(buf.readBigUInt64BE(readPos + 2));
          offset = 10;
        }
        const maskLen = masked ? 4 : 0;
        if (totalLen - readPos < offset + maskLen + len) break;

        const dataStart = readPos + offset + maskLen;
        let payload;
        if (masked) {
          const m = readPos + offset;
          const m0 = buf[m], m1 = buf[m + 1], m2 = buf[m + 2], m3 = buf[m + 3];
          payload = Buffer.allocUnsafe(len);
          for (let i = 0; i < len; i++) {
            const k = i & 3;
            payload[i] = buf[dataStart + i] ^ (k === 0 ? m0 : (k === 1 ? m1 : (k === 2 ? m2 : m3)));
          }
        } else {
          payload = buf.subarray(dataStart, dataStart + len);
        }
        readPos = dataStart + len;

        if (opcode === 0x8) {
          try { sock.write(encodeWsFrame(0x8, EMPTY_BUF)); } catch {}
          sock.end();
          onClose();
          return;
        }
        if (opcode === 0x9) {
          try { sock.write(encodeWsFrame(0xa, payload)); } catch {}
          continue;
        }
        if (opcode === 0xa) continue;
        if (opcode === 0x1 || opcode === 0x2) {
          if (fin) {
            fragChunks = [];
            fragOpcode = 0;
            onMessage(payload.toString("utf8"));
          } else {
            fragOpcode = opcode;
            fragChunks = [payload];
          }
        } else if (opcode === 0x0 && fragOpcode !== 0) {
          fragChunks.push(payload);
          if (fin) {
            const full = Buffer.concat(fragChunks);
            fragChunks = [];
            fragOpcode = 0;
            onMessage(full.toString("utf8"));
          }
        }
      }
      if (readPos >= totalLen) buf = EMPTY_BUF;
      else if (readPos > 0) buf = buf.subarray(readPos);
    },
  };
}
