import { useEffect, useRef, useState } from "react";
import { fmtTime } from "../../format";
import { useT } from "../../i18n";
import { eachSource, mixApi, type Controls, type MixInfo, type mixBounds } from "../../mixApi";
import { useToast } from "../ui/Toast";

type Props = {
  id: string; controls: Controls; bounds: ReturnType<typeof mixBounds>; muted: boolean;
  onMeter(v: MixInfo | null): void;
};

/** Fit the visible shape to its own lane even for a faint secondary microphone. */
function envelope(peaks: number[]) {
  const scale = 14 / Math.max(.000001, ...peaks);
  return peaks.map((peak, i) => {
    const h = (peak * scale).toFixed(2);
    return "M" + (i+.5) + " -" + h + "V" + h;
  }).join("");
}

function useWaveforms(id: string, source: Controls["source"], each?: string) {
  const [shapes, setShapes] = useState<Record<string, { path: string; width: number }> | null>({});
  useEffect(() => {
    let live = true;
    setShapes({});
    (each ? mixApi.waveforms(id, source, each) : mixApi.waveforms(id, source)).then(({ tracks }) => {
      if (live) setShapes(Object.fromEntries(tracks.map((w) =>
        [w.id, { path: envelope(w.peaks), width: w.peaks.length }])));
    }, () => { if (live) setShapes(null); });
    return () => { live = false; };
  }, [id, source, each]);
  return shapes;
}

/** A single stream and clock for all mics. Re-render at most 30 s when a control changes. */
export function MixPreview({ id, controls, bounds, muted, onMeter }: Props) {
  const { t } = useT();
  const toast = useToast();
  const waves = useWaveforms(id, controls.source, eachSource(controls));
  const audio = useRef<HTMLAudioElement>(null);
  const resume = useRef({ time: 0, playing: false, start: -1, origin: 0 });
  const [start, setStart] = useState("0");
  const [duration, setDuration] = useState("15");
  const [enabled, setEnabled] = useState(false);
  const [pending, setPending] = useState(false);
  const [position, setPosition] = useState(0);
  const [meta, setMeta] = useState<MixInfo>();
  const valid = start !== "" && duration !== "" && +start >= 0 && +start < bounds.duration
    && +duration > 0 && +duration <= 30;

  useEffect(() => {
    const element = audio.current;
    if (!element) return;
    onMeter(null);
    setMeta(undefined);
    if (!enabled || muted || !valid) {
      setPending(false);
      resume.current.playing = false;
      return;
    }
    const controller = new AbortController();
    let url: string | undefined;
    const offset = +start;
    setPending(true);
    const timer = setTimeout(async () => {
      try {
        const result = await mixApi.preview(id, controls, offset, +duration, controller.signal);
        if (controller.signal.aborted) return;
        const data = result.info;
        url = URL.createObjectURL(result.audio);
        const previous = resume.current;
        const at = offset === previous.start ? previous.time + previous.origin - data.origin_s : 0;
        const target = at >= 0 && at < data.frames / data.rate ? at : 0;
        element.onloadedmetadata = () => {
          if (controller.signal.aborted) return;
          element.currentTime = target;
          setPosition(target);
          setPending(false);
          if (previous.playing) void element.play().catch((e) => {
            if (!controller.signal.aborted && e?.name !== "AbortError") {
              toast.error(new Error(t(e?.name === "NotAllowedError" ? "listen.blocked" : "listen.failed")));
            }
          });
        };
        element.onerror = () => {
          if (!controller.signal.aborted) {
            setPending(false);
            setEnabled(false);
            toast.error(new Error(t("listen.failed")));
          }
        };
        element.src = url;
        resume.current = { ...previous, start: offset, origin: data.origin_s };
        onMeter(data);
        setMeta(data);
      } catch (error) {
        if (!controller.signal.aborted) {
          setEnabled(false);
          toast.error(error);
        }
      }
    }, 180);
    return () => {
      clearTimeout(timer);
      controller.abort();
      element.onloadedmetadata = null;
      element.onerror = null;
      if (url) {
        if (element.readyState >= 1) {
          resume.current = { ...resume.current, time: element.currentTime, playing: !element.paused };
        }
        element.pause();
        element.removeAttribute("src");
        element.load();
        URL.revokeObjectURL(url);
      }
    };
  }, [enabled, muted, valid, controls, start, duration, id, onMeter, toast, t]);

  const solo = controls.tracks.some((c) => c.solo && !c.mute);
  const played = Math.max(0, Math.min(bounds.duration, Number(start) + (meta ? position : 0)));
  const seek = (ratio: number) => {
    const seconds = Math.min(ratio * bounds.duration, Math.max(0, bounds.duration - 1/48000));
    const player = audio.current;
    if (meta && player && seconds >= +start && seconds < +start + player.duration) {
      player.currentTime = seconds - +start;
      setPosition(player.currentTime);
    } else {
      setStart(String(Math.max(0, Math.floor(seconds*1000)/1000)));
    }
  };
  return <div className="mix-preview">
    <strong>{t("mix.length", { duration: fmtTime(bounds.duration), start: bounds.origin.toFixed(3) })}</strong>
    <div className="mix-lanes">
      {bounds.lanes.map((lane, i) => {
        const c = controls.tracks[i];
        const wave = waves?.[c.id];
        return <div key={c.id} className="mix-lane" aria-hidden="true">
          <div style={{ left: (100*lane.start/bounds.duration)+"%", width: (100*lane.length/bounds.duration)+"%",
            opacity: c.mute || (solo && !c.solo) ? .23 : 1 }}>
            {wave && <svg viewBox={"0 -16 " + wave.width + " 32"} preserveAspectRatio="none">
              <path d={wave.path} stroke="currentColor" strokeWidth="1.1" />
            </svg>}
            <b>{i+1}</b>
          </div>
        </div>;
      })}
      {valid && <span className="mix-window" style={{
        left: 100*(+start)/bounds.duration+"%",
        width: 100*Math.min(+duration, bounds.duration-(+start))/bounds.duration+"%",
      }} />}
      <span className="mix-playhead" style={{ left: (100*played/bounds.duration)+"%" }} />
      <input type="range" aria-label={t("mix.playhead")} value={played} min={0} max={bounds.duration}
        aria-valuetext={fmtTime(played)} step={.05} onChange={(e) => seek(+e.target.value / bounds.duration)} />
    </div>
    <div className="mix-ruler muted">
      <span>{fmtTime(0)}</span>
      <span>{t(waves === null ? "mix.noWaves" : "mix.waves")}</span>
      <span>{fmtTime(bounds.duration)}</span>
    </div>
    <div className="trial-range">
      <label>{t("mix.position")}<input type="number" value={start} step="any" min={0} max={bounds.duration}
           onChange={(e) => setStart(e.target.value)}/></label>
      <label>{t("mix.duration")}<input type="number" min={.001} max={30} step="any" value={duration}
           onChange={(e) => setDuration(e.target.value)} /></label>
      {!enabled ? <button type="button" onClick={() => setEnabled(true)} disabled={muted || !valid}>{t("mix.preview")}</button>
        : <span role="status">{pending ? t("mix.previewing") : fmtTime(played)}</span>}
    </div>
    {!valid && <p role="alert" className="warn">{t("mix.rangeError")}</p>}
    <audio controls aria-label={t("mix.preview")} ref={audio} hidden={!meta}
      onTimeUpdate={(e) => { if (e.currentTarget.src) setPosition(e.currentTarget.currentTime); }} />
    {meta && <span className="muted">{t("mix.ready", { duration: fmtTime(meta.frames / meta.rate), gain: meta.gain_db.toFixed(2) })}</span>}
    <p className="muted">{t("mix.refresh")}</p>
  </div>;
}
