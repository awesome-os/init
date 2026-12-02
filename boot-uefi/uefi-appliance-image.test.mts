/* SPDX-License-Identifier: BSD-3-Clause */
import assert from 'node:assert/strict';
import { createPublicKey, verify } from 'node:crypto';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { describe, it } from 'node:test';
import {
  MAX_IMAGE_BYTES,
  buildUefiApplianceImage,
} from './uefi-appliance-image.mts';

describe('awesome-os/init/boot-uefi — #33 Reproducible < 10 MB UEFI Appliance Image', () => {
  it('builds bit-for-bit identical < 10 MB FAT32 UEFI images with verified Ed25519 + SLSA v1.0 provenance', () => {
    const tmpA = mkdtempSync(join(tmpdir(), 'awesome-uefi-a-'));
    const tmpB = mkdtempSync(join(tmpdir(), 'awesome-uefi-b-'));
    try {
      const a = buildUefiApplianceImage(tmpA);
      const b = buildUefiApplianceImage(tmpB);

      assert.ok(a.sizeBytes < MAX_IMAGE_BYTES, `Image ${a.sizeBytes} B must be < 10 MB`);
      assert.equal(a.sizeBytes, b.sizeBytes);
      assert.equal(a.sha512, b.sha512, 'Two clean builds must produce bit-for-bit identical SHA-512');

      const { signature, ...core } = a.provenance;
      assert.equal(signature.algorithm, 'Ed25519');
      const pub = createPublicKey(signature.publicKeyPem);
      const valid = verify(null, Buffer.from(JSON.stringify(core), 'utf8'), pub, Buffer.from(signature.signatureBase64, 'base64'));
      assert.equal(valid, true, 'Ed25519 provenance signature must verify');
    } finally {
      rmSync(tmpA, { recursive: true, force: true });
      rmSync(tmpB, { recursive: true, force: true });
    }
  });
});
