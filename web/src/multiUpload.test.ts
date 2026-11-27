import { commonName } from "./multiUpload";

test("commonName: the shared start of the file names, without separators or extensions", () => {
  expect(commonName(["Ep12_host.wav", "Ep12_guest.wav", "Ep12_cohost.wav"])).toBe("Ep12");
  expect(commonName(["Interview 2026-11-20 - Mic 1.wav", "Interview 2026-11-20 - Mic 2.wav"])).toBe("Interview 2026-11-20 - Mic");
  expect(commonName(["ZOOM0001_Tr1.WAV", "ZOOM0001_Tr2.WAV"])).toBe("ZOOM0001_Tr");
  expect(commonName(["a.wav", "b.wav"])).toBeNull();
  expect(commonName(["ab_1.wav", "ab_2.wav"])).toBeNull(); // too short to be a name
  expect(commonName(["only.wav"])).toBeNull();
});
