import { useId, useLayoutEffect, useRef } from 'react';
import type { ButtonHTMLAttributes, PointerEvent, ReactNode } from 'react';
import { animate, motion, useMotionValue } from 'motion/react';
import { Check, ChevronRight, X } from 'lucide-react';
import type { LucideIcon } from 'lucide-react';

export function IconButton({ icon: Icon, label, className = '', ...props }:
  ButtonHTMLAttributes<HTMLButtonElement> & { icon: LucideIcon; label: string }) {
  return <button type="button" className={`glint icon-button ${className}`} aria-label={label} title={label} {...props}>
    <Icon size={22} strokeWidth={1.8} aria-hidden="true" />
  </button>;
}

export function TileIcon({ icon: Icon, tone = 'blue' }: { icon: LucideIcon; tone?: string }) {
  return <span className={`tile-icon inline-grid shrink-0 place-items-center ${tone}`} aria-hidden="true"><Icon size={20} strokeWidth={1.85} /></span>;
}

export function Section({ title, children, className = '' }: { title?: string; children: ReactNode; className?: string }) {
  return <section className={`section ${className}`}>
    {title && <h2>{title}</h2>}
    <div className="group">{children}</div>
  </section>;
}

export function Row({ icon, title, detail, value, onClick, onContextMenu, selected, disabled, tone, id }:
  { icon?: LucideIcon; title: string; detail?: string; value?: string; tone?: string; onClick: () => void;
    selected?: boolean; disabled?: boolean; id?: string; onContextMenu?: ButtonHTMLAttributes<HTMLButtonElement>['onContextMenu'] }) {
  const copy = <span className="row-copy flex min-w-0 flex-col"><span>{title}</span>{detail && <span className="row-note">{detail}</span>}</span>;
  return <button type="button" id={id} className={`row ${icon ? 'with-icon' : ''}`} onClick={onClick}
    onContextMenu={onContextMenu} aria-pressed={selected} disabled={disabled}>
    {icon && <TileIcon icon={icon} tone={tone} />}
    {value ? <span className="row-labels">{copy}<span className="row-value">{value}</span></span> : copy}
    {selected === true ? <Check className="row-check" size={21} /> : selected === undefined ? <ChevronRight className="row-chevron" size={17} /> : <span className="row-check" />}
  </button>;
}

export function Toggle({ title, value, onChange, icon, tone, id, disabled }:
  { title: string; value: boolean; onChange: (checked: boolean) => void; icon?: LucideIcon; tone?: string; id?: string; disabled?: boolean }) {
  return <label className={`row ${icon ? 'with-icon' : ''}`}>
    {icon && <TileIcon icon={icon} tone={tone} />}<span className="row-copy">{title}</span>
    <input id={id} type="checkbox" role="switch" className="switch" checked={value} disabled={disabled} onChange={e => onChange(e.target.checked)} />
  </label>;
}

export function Sheet({ title, dismiss, back = dismiss, blockDismiss = false, allowEscapeWhenBlocked = false, reduced, compact, children, footer, leading, label = '关闭', returnFocus }:
  { title: string; dismiss: () => void; back?: () => void; blockDismiss?: boolean; allowEscapeWhenBlocked?: boolean; reduced: boolean; compact: boolean;
    children: ReactNode; footer?: ReactNode; leading?: ReactNode; label?: string; returnFocus?: HTMLElement | null }) {
  const dialog = useRef<HTMLDialogElement>(null);
  const titleId = useId();
  const close = useRef<HTMLButtonElement>(null);
  const content = useRef<HTMLDivElement>(null);
  const y = useMotionValue(0);
  const anim = useRef<{ stop: () => void } | null>(null);
  const finger = useRef<{ id: number; y: number; lastY: number; time: number; speed: number } | null>(null);
  const backdrop = useRef(false);

  useLayoutEffect(() => {
    const el = dialog.current!;
    const returnTo = returnFocus ?? document.activeElement;
    el.showModal();
    (el.querySelector<HTMLElement>('[data-initial-focus]') ?? close.current ?? content.current)?.focus({ preventScroll: true });
    return () => {
      anim.current?.stop();
      el.close();
      // Parent controls may still be disabled during React's unmount cleanup.
      // Restore after the commit removes that modal-only state, without a timer.
      queueMicrotask(() => {
        if (returnTo instanceof HTMLElement && returnTo.isConnected && !returnTo.hidden && !returnTo.matches(':disabled')) returnTo.focus({ preventScroll: true });
      });
    };
  }, []);

  useLayoutEffect(() => {
    if (compact && !reduced) {
      y.set(26);
      anim.current = animate(y, 0, { type: 'spring', stiffness: 470, damping: 42 });
    }
    return () => anim.current?.stop();
  }, []);

  useLayoutEffect(() => {
    if (!blockDismiss && compact && !reduced) return;
    anim.current?.stop();
    anim.current = null;
    finger.current = null;
    y.set(0);
  }, [blockDismiss, compact, reduced, y]);

  function start(e: PointerEvent) {
    if (!compact || blockDismiss || !e.isPrimary || e.button !== 0) return;
    anim.current?.stop();
    anim.current = null;
    e.currentTarget.setPointerCapture(e.pointerId);
    finger.current = { id: e.pointerId, y: e.clientY - y.get(), lastY: e.clientY, time: e.timeStamp, speed: 0 };
  }
  function move(e: PointerEvent) {
    const grab = finger.current;
    if (grab?.id !== e.pointerId) return;
    const dt = e.timeStamp - grab.time;
    if (dt > 0) grab.speed = dt < 90 ? (e.clientY - grab.lastY) / dt * 1000 : 0;
    grab.lastY = e.clientY;
    grab.time = e.timeStamp;
    const travel = e.clientY - grab.y;
    y.set(travel < 0 ? travel * .16 : travel);
  }
  function release(e: PointerEvent, canceled: boolean) {
    const grab = finger.current;
    if (grab?.id !== e.pointerId) return;
    finger.current = null;
    const velocity = !canceled && e.timeStamp - grab.time < 90 ? Math.max(-1600, Math.min(1600, grab.speed)) : 0;
    const goAway = !canceled && !blockDismiss && y.get() > 12 && y.get() + velocity * .14 > 110;
    if (reduced) {
      y.set(0);
      if (goAway) dismiss();
      return;
    }
    const slide = animate(y, goAway ? (dialog.current?.offsetHeight ?? 500) + 12 : 0,
      { type: 'spring', stiffness: 490, damping: 45, velocity });
    anim.current = slide;
    if (goAway) void slide.then(() => { if (anim.current === slide) dismiss(); });
  }
  function requestClose(action: () => void, allowBlocked = false) {
    if (blockDismiss && !allowBlocked) return;
    anim.current?.stop();
    anim.current = null;
    finger.current = null;
    y.set(0);
    action();
  }

  return <dialog ref={dialog} aria-labelledby={titleId} className="sheet" onCancel={e => { e.preventDefault(); requestClose(back, allowEscapeWhenBlocked); }}
    onPointerDown={e => { backdrop.current = e.target === e.currentTarget; }}
    onClick={e => { if (backdrop.current && e.target === e.currentTarget) requestClose(dismiss); }}>
    <motion.div className="sheet-card" style={{ y }}>
      {compact && <div className={`grab-zone ${blockDismiss ? 'locked' : ''}`} aria-hidden="true" onPointerDown={start} onPointerMove={move}
        onPointerUp={e => release(e, false)} onPointerCancel={e => release(e, true)} onLostPointerCapture={e => release(e, true)}><span /></div>}
      <header className="sheet-header">
        {leading}
        <h2 id={titleId}>{title}</h2>
        <button ref={close} type="button" className="icon-button close-button" title={label} aria-label={label} disabled={blockDismiss} onClick={() => requestClose(dismiss)}><X size={20} /></button>
      </header>
      <div className="sheet-scroll" ref={content} tabIndex={-1}>{children}</div>
      {footer && <footer className="sheet-actions">{footer}</footer>}
    </motion.div>
  </dialog>;
}
