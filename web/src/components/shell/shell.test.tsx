import { act, cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { api, notifyModulesChanged, type ModuleInfo, type Project } from "../../api";
import { GpuStatusCard } from "./GpuStatusCard";
import { ShellContext } from "./ShellContext";
import { Sidebar } from "./Sidebar";
import { Topbar } from "./Topbar";

const STATES = ["done", "ready", "processing", "failed", "done", "needs_stream", "scanning"];
const projects = STATES.map((state, i) => ({ id: `p${i}`, name: `Proj ${i}`, created: 1000 + i, state })) as unknown as Project[];
const gpu = { id: "denoise", name: "Denoise", device: "gpu", state: "installed", step: null, detail: { gpu: "RTX 5070 Ti", speed_x: 13.9 } } as ModuleInfo;

beforeEach(() => {
  vi.spyOn(api, "projects").mockResolvedValue({ projects, total_bytes: 0, free_bytes: 0 });
  vi.spyOn(api, "modules").mockResolvedValue({ modules: [gpu] });
});
afterEach(() => { cleanup(); vi.restoreAllMocks(); });

describe("Sidebar", () => {
  it("shows 5 recent projects newest first and a count of 7", async () => {
    render(<Sidebar route={{ name: "home" }} open={false} onClose={() => {}} />);
    await waitFor(() => expect(screen.getAllByRole("link", { name: /Proj \d/ })).toHaveLength(5));
    const links = screen.getAllByRole("link", { name: /Proj \d/ });
    expect(links.map((a) => a.textContent)).toEqual(["Proj 6", "Proj 5", "Proj 4", "Proj 3", "Proj 2"]);
    expect(links[0].getAttribute("href")).toBe("#/p/p6");
    expect(screen.getByRole("link", { name: /Projects/ }).textContent).toContain("7");
  });
  it("keeps the open project or its parent visible when five newer recordings arrive", async () => {
    const grouped = [...projects];
    grouped[0] = { ...grouped[0], group_id: "g1" };
    vi.mocked(api.projects).mockResolvedValue({ projects: grouped,
      groups: [{ id: "g1", name: "Studio", created: 1000 }], total_bytes: 0, free_bytes: 0 });
    const mount = (id: string) => <Sidebar route={{ name: "project", id }} open={false} onClose={() => {}} />;
    const { rerender, container } = render(mount("p1"));
    await screen.findByRole("link", { name: "Proj 6" });
    const recent = () => Array.from(container.querySelectorAll(".recent-item"));
    expect(recent()).toHaveLength(5);
    expect(recent()[0].getAttribute("href")).toBe("#/p/p1");
    expect(recent()[0].getAttribute("aria-current")).toBe("location");
    rerender(mount("p0"));
    expect(recent()[0].getAttribute("href")).toBe("#/g/g1");
    expect(recent()[0].textContent).toContain("Studio");
    expect(recent().slice(1).map((r) => r.textContent)).toEqual(["Proj 6", "Proj 5", "Proj 4", "Proj 3"]);
    expect(screen.queryByRole("link", { name: "Proj 0" })).toBeNull();
  });
  it("a delayed poll cannot replace a completed rename with its earlier name", async () => {
    const data = { projects, total_bytes: 0, free_bytes: 0 };
    let release!: (value: typeof data) => void;
    vi.mocked(api.projects).mockReturnValueOnce(new Promise<typeof data>((ok) => { release = ok; }))
      .mockResolvedValueOnce({ ...data, projects: projects.map((p) => p.id === "p6" ? { ...p, name: "Edited" } : p) });
    render(<Sidebar route={{ name: "home" }} open={false} onClose={() => {}} />);
    act(() => { window.dispatchEvent(new Event("afix:projects-changed")); });
    await screen.findByRole("link", { name: "Edited" });
    await act(async () => { release(data); });
    expect(screen.queryByRole("link", { name: "Proj 6" })).toBeNull();
    expect(screen.getByRole("link", { name: "Edited" })).toBeTruthy();
  });
  it("a multitrack project is one recent entry (with its track count) and counts once", async () => {
    const tracks = [0, 1, 2].map((i) => ({ id: `t${i}`, name: `Ep9_${i}.wav`, created: 2000 + i, state: "done", group_id: "g1", track: i }));
    vi.mocked(api.projects).mockResolvedValue({ projects: [...projects, ...tracks] as unknown as Project[], groups: [{ id: "g1", name: "Ep9", created: 2000 }],
                                                total_bytes: 0, free_bytes: 0 } as any);
    render(<Sidebar route={{ name: "home" }} open={false} onClose={() => {}} />);
    const ep = await screen.findByRole("link", { name: /^Ep9/ });
    expect(ep.getAttribute("href")).toBe("#/g/g1");
    expect(ep.textContent).toContain("3 tracks");
    expect(screen.queryByRole("link", { name: /Ep9_\d/ })).toBeNull();
    expect(screen.getByRole("link", { name: /^Projects/ }).textContent).toContain("8"); // 7 single + 1 multitrack
  });
  it("the brand shows the bar mark, not text", async () => {
    const { container } = render(<Sidebar route={{ name: "home" }} open={false} onClose={() => {}} />);
    const mark = container.querySelector(".brand img.brand-mark") as HTMLImageElement;
    expect(mark.getAttribute("src")).toBe("/favicon.svg");
    expect(mark.getAttribute("alt")).toBe(""); // the name next to it is the label
    await waitFor(() => screen.getAllByRole("link", { name: /Proj \d/ }));
  });
  it("marks Projects current on a project route", async () => {
    render(<Sidebar route={{ name: "project", id: "p1" }} open={false} onClose={() => {}} />);
    await waitFor(() => screen.getAllByRole("link", { name: /Proj \d/ }));
    expect(screen.getByRole("link", { name: /^Projects/ }).getAttribute("aria-current")).toBe("page");
    expect(screen.getByRole("link", { name: "Settings" }).getAttribute("aria-current")).toBeNull();
  });
  it("refetches when projects change", async () => {
    render(<Sidebar route={{ name: "home" }} open={false} onClose={() => {}} />);
    await waitFor(() => expect(api.projects).toHaveBeenCalledTimes(1));
    window.dispatchEvent(new Event("afix:projects-changed"));
    await waitFor(() => expect(api.projects).toHaveBeenCalledTimes(2));
  });
  it("updates the GPU card from a modules-changed event without refetching", async () => {
    render(<Sidebar route={{ name: "home" }} open={false} onClose={() => {}} />);
    await screen.findByText("GPU ready");
    act(() => notifyModulesChanged({ ...gpu, state: "installing", step: "pull", detail: {} }));
    await waitFor(() => expect(screen.queryByText("GPU ready")).toBeNull());
    expect(api.modules).toHaveBeenCalledTimes(1);
  });
  it("labels itself Main navigation", async () => {
    render(<Sidebar route={{ name: "home" }} open={false} onClose={() => {}} />);
    expect(await screen.findByRole("complementary", { name: "Main navigation" })).toBeTruthy();
    expect(await screen.findByText("GPU ready")).toBeTruthy();
  });
  it("closes the drawer on any link click, even to the current hash", async () => {
    const onClose = vi.fn();
    const { container } = render(<Sidebar route={{ name: "home" }} open={true} onClose={onClose} />);
    await waitFor(() => screen.getAllByRole("link", { name: /Proj \d/ }));
    const links = Array.from(container.querySelectorAll("a"));
    expect(links.length).toBe(1 + 3 + 5 + 1);
    links.forEach((a) => fireEvent.click(a));
    expect(onClose).toHaveBeenCalledTimes(links.length);
  });
});

describe("GpuStatusCard", () => {
  it("shows ready and detail", () => {
    render(<GpuStatusCard module={gpu} />);
    expect(screen.getByText("GPU ready")).toBeTruthy();
    expect(screen.getByText("RTX 5070 Ti · 13.9× realtime")).toBeTruthy();
    expect(screen.getByRole("link").getAttribute("href")).toBe("#/modules");
  });
  it("shows not installed when undefined", () => {
    render(<GpuStatusCard module={undefined} />);
    expect(screen.getByText("Background repair not installed")).toBeTruthy();
  });
});

describe("Topbar", () => {
  it("hamburger calls openNav; crumbs link except last", () => {
    const openNav = vi.fn();
    render(<ShellContext.Provider value={{ openNav }}><Topbar crumbs={[<a key="a" href="#/">Projects</a>, "Now"]} /></ShellContext.Provider>);
    fireEvent.click(screen.getByRole("button", { name: "Open navigation" }));
    expect(openNav).toHaveBeenCalled();
    expect(screen.getByText("Now").closest("a")).toBeNull();
  });
  it("while background repair installs, the hamburger carries a dot and says why", () => {
    const gpu = { id: "denoise", name: "D", device: "gpu", state: "downloading", step: "download", detail: { pct: 10 } } as ModuleInfo;
    const { rerender } = render(<ShellContext.Provider value={{ openNav: () => {}, gpu }}><Topbar crumbs={["Now"]} /></ShellContext.Provider>);
    expect(screen.getByTestId("nav-installing")).toBeTruthy();
    expect(screen.getByRole("button", { name: "Open navigation (installing background repair)" })).toBeTruthy();
    rerender(<ShellContext.Provider value={{ openNav: () => {}, gpu: { ...gpu, state: "installed" } }}><Topbar crumbs={["Now"]} /></ShellContext.Provider>);
    expect(screen.queryByTestId("nav-installing")).toBeNull();
  });
});
