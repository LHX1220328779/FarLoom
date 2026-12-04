"""Shared, theme-aware presentation for the GTK 3 windows."""

import os

import gi

gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk, Pango

from .theme import CSS, GUTTER


def _update_palette(window):
    context = window.get_style_context()
    theme = os.environ.get("GTK_THEME") or window.get_settings().props.gtk_theme_name or ""
    high_contrast = "highcontrast" in "".join(c for c in theme.casefold() if c.isalnum())
    found, background = context.lookup_color("theme_bg_color")
    dark = found and .2126 * background.red + .7152 * background.green + .0722 * background.blue < .5
    for name, enabled in (("fl-standard-contrast", not high_contrast), ("fl-dark", dark),
                          ("fl-high-contrast", high_contrast)):
        if enabled and not context.has_class(name):
            context.add_class(name)
        elif not enabled and context.has_class(name):
            context.remove_class(name)


def style(window):
    screen = window.get_screen()
    if not getattr(screen, "_farloom_style", None):
        provider = Gtk.CssProvider()
        provider.load_from_data(CSS)
        Gtk.StyleContext.add_provider_for_screen(screen, provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
        screen._farloom_style = provider
    window.get_style_context().add_class("farloom-window")
    _update_palette(window)
    window.connect("style-updated", _update_palette)


class ResponsiveHeader(Gtk.HeaderBar):
    """Uses labelled navigation at wide sizes and native icons in compact space."""
    def __init__(self, title):
        super().__init__(title=title, show_close_button=True)
        self._caption_source = None
        self._compact = False
        self._desired_compact = False
        self.connect("size-allocate", self._fit)
        self.connect("destroy", self._destroyed)

    def _buttons(self):
        return [w for w in self.get_children() if w.get_visible() and hasattr(w, "_farloom_caption")]

    def _fit(self, _, allocation):
        buttons = self._buttons()
        if not buttons:
            return
        extra = max(w.create_pango_layout(w.get_label()).get_pixel_size()[0]
                    - w._farloom_caption.get_preferred_width()[0] for w in buttons)
        # HeaderBar centres its title between equally sized start/end areas.
        required = self.get_preferred_width()[0] + 2 * max(0, extra)
        self._desired_compact = allocation.width < required
        if self._desired_compact != self._compact and self._caption_source is None:
            self._caption_source = GLib.idle_add(self._apply_captions)

    def _apply_captions(self):
        self._caption_source = None
        self._compact = self._desired_compact
        for widget in self._buttons():
            widget._farloom_caption.set_visible(not self._compact)
        self.queue_resize()
        return False

    def _destroyed(self, _):
        if self._caption_source is not None:
            GLib.source_remove(self._caption_source)
            self._caption_source = None


def nav_header(title):
    header = ResponsiveHeader(title)
    header.get_style_context().add_class("fl-nav")
    return header


def label(text="", *, dim=False, bold=False, scale=1., wrap=False, max_lines=None, hyphenate=True):
    widget = Gtk.Label(label=text, xalign=0)
    if dim:
        widget.get_style_context().add_class("fl-quiet")
    if bold or scale != 1. or not hyphenate:
        attrs = Pango.AttrList()
        if bold:
            attrs.insert(Pango.attr_weight_new(Pango.Weight.BOLD))
        if scale != 1.:
            attrs.insert(Pango.attr_scale_new(scale))
        if not hyphenate:
            attrs.insert(Pango.attr_insert_hyphens_new(False))
        widget.set_attributes(attrs)
    if wrap:
        widget.set_line_wrap(True)
        widget.set_line_wrap_mode(Pango.WrapMode.WORD_CHAR)
        widget.set_max_width_chars(54)
        if max_lines is not None:
            widget.set_lines(max_lines)
    if not wrap or max_lines is not None:
        widget.set_ellipsize(Pango.EllipsizeMode.END)
    return widget


def button(icon, caption, callback, *, icon_only=False, primary=False, flat=False, compact=False):
    widget = Gtk.Button.new_from_icon_name(icon, Gtk.IconSize.BUTTON) if icon_only else Gtk.Button(label=caption)
    if icon_only or flat:
        widget.set_relief(Gtk.ReliefStyle.NONE)
    if icon_only:
        widget.set_tooltip_text(caption)
    elif icon:
        widget.set_image(Gtk.Image.new_from_icon_name(icon, Gtk.IconSize.BUTTON))
        widget.set_always_show_image(True)
    if compact and not icon_only:
        widget.set_tooltip_text(caption)

        def fit_caption(child):
            if isinstance(child, Gtk.Label):
                child.set_ellipsize(Pango.EllipsizeMode.END)
                child.set_width_chars(0)
                child.set_no_show_all(True)
                child.show()
                widget._farloom_caption = child
            elif isinstance(child, Gtk.Container):
                for item in child.get_children():
                    fit_caption(item)

        fit_caption(widget.get_child())
    context = widget.get_style_context()
    context.add_class("fl-control")
    if icon_only:
        context.add_class("fl-icon")
    if primary:
        context.add_class("fl-primary")
        context.add_class("suggested-action")
    widget.get_accessible().set_name(caption)
    widget.connect("clicked", callback)
    return widget


def column(spacing=0):
    return Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=spacing)


def scrolled(content):
    scroll = Gtk.ScrolledWindow()
    scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
    scroll.set_shadow_type(Gtk.ShadowType.NONE)
    scroll.add(content)
    return scroll


def tile(icon, size=22):
    widget = Gtk.Image.new_from_icon_name(icon, Gtk.IconSize.DIALOG)
    widget.set_pixel_size(size)
    widget.set_valign(Gtk.Align.CENTER)
    widget.get_style_context().add_class("fl-tile")
    return widget


class ContentSection(Gtk.Box):
    """Keeps a group's native background outside its internal content padding."""
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL)
        self.get_style_context().add_class("fl-group")
        self.body = column(12)
        self.body.set_border_width(GUTTER)
        Gtk.Box.pack_start(self, self.body, True, True, 0)

    def pack_start(self, widget, expand, fill, padding):
        self.body.pack_start(widget, expand, fill, padding)


def section(title, detail=None):
    """A grouped native content surface. Add controls with ordinary pack_start."""
    group = ContentSection()
    heading = label(title, bold=True, wrap=True)
    heading.get_style_context().add_class("fl-section-heading")
    group.pack_start(heading, False, False, 0)
    if detail:
        group.pack_start(label(detail, dim=True, wrap=True), False, False, 0)
    return group


class ResponsiveActions(Gtk.FlowBox):
    """Native wrapping action rows, including actions shown by current state."""
    def __init__(self, spacing=8):
        super().__init__()
        self.set_selection_mode(Gtk.SelectionMode.NONE)
        self.set_min_children_per_line(1)
        self.set_max_children_per_line(4)
        self.set_column_spacing(spacing)
        self.set_row_spacing(spacing)
        self.get_style_context().add_class("fl-actions")

    def add(self, widget):
        Gtk.Container.add(self, widget)
        item = widget.get_parent()
        item.set_can_focus(False)
        widget.connect("notify::visible", lambda w, _: item.set_visible(w.get_visible()))


def flow(spacing=8):
    return ResponsiveActions(spacing)


class AdaptiveForm(Gtk.Grid):
    """Moves captions above fields in compact windows without recreating fields."""
    def __init__(self, fields, spacing=12):
        super().__init__(column_spacing=spacing, row_spacing=spacing)
        self.get_style_context().add_class("fl-form")
        self.fields = []
        self.compact = True
        self._desired_compact = True
        self._layout_source = None
        for i, (name, control) in enumerate(fields):
            caption = label(name, wrap=True)
            caption.set_mnemonic_widget(control)
            caption.set_valign(Gtk.Align.CENTER)
            control.set_hexpand(True)
            control.set_halign(Gtk.Align.FILL)
            control.get_accessible().set_name(name)
            if isinstance(control, Gtk.Entry):
                control.set_width_chars(12)
                control.set_max_width_chars(36)
            if isinstance(control, Gtk.ComboBox):
                for cell in control.get_cells():
                    if isinstance(cell, Gtk.CellRendererText):
                        cell.set_property("ellipsize", Pango.EllipsizeMode.END)
                        cell.set_property("width-chars", 12)
                        cell.set_property("max-width-chars", 30)
            self.fields.append((caption, control))
            self.attach(caption, 0, i * 2, 1, 1)
            self.attach(control, 0, i * 2 + 1, 1, 1)
        self.connect("size-allocate", self._fit)
        self.connect("destroy", self._destroyed)

    def _fit(self, _, allocation):
        required = max((c.get_preferred_width()[1] + w.get_preferred_width()[0]
                        for c, w in self.fields), default=0) + self.get_column_spacing() * 3
        self._desired_compact = allocation.width < max(480, required)
        if self._desired_compact == self.compact or self._layout_source is not None:
            return
        # Grid attachment changes inside size-allocate can miss the current resize.
        # Coalesce the change after allocation, preserving the same focused fields.
        self._layout_source = GLib.idle_add(self._apply_layout)

    def _apply_layout(self):
        self._layout_source = None
        compact = self._desired_compact
        if compact == self.compact:
            return False
        self.compact = compact
        for i, (caption, control) in enumerate(self.fields):
            self.child_set_property(caption, "top-attach", i * 2 if compact else i)
            self.child_set_property(control, "top-attach", i * 2 + 1 if compact else i)
            self.child_set_property(control, "left-attach", 0 if compact else 1)
        self.queue_resize()
        return False

    def _destroyed(self, _):
        if self._layout_source is not None:
            GLib.source_remove(self._layout_source)
            self._layout_source = None


def form(fields, *, spacing=12):
    return AdaptiveForm(fields, spacing)
