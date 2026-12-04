"""On-demand native display selector for a single live stream."""

from gi.repository import Gtk

from .presentation import button, column, label, nav_header, scrolled, style


class DisplayPicker(Gtk.Dialog):
    def __init__(self, parent, task):
        super().__init__(title="显示器", transient_for=parent, modal=True, destroy_with_parent=True)
        self.task = task
        self.pending = self.target = None
        self.outputs = {}
        self.set_default_size(360, 156)
        style(self)
        header = nav_header("显示器")
        self.reload = button("view-refresh-symbolic", "刷新显示器", lambda _: self.request(), icon_only=True)
        header.pack_end(self.reload)
        self.set_titlebar(header)
        body = column(8)
        body.set_border_width(14)
        self.status = label(dim=True, wrap=True)
        body.pack_start(self.status, False, False, 0)
        self.rows = column(4)
        self.scroll = scrolled(self.rows)
        self.scroll.set_max_content_height(360)
        self.scroll.set_propagate_natural_height(True)
        body.pack_start(self.scroll, True, True, 0)
        self.get_content_area().pack_start(body, True, True, 0)
        self.connect("response", lambda *_: self.destroy())
        self.connect("close", lambda *_: self.response(Gtk.ResponseType.CLOSE))
        self.show_all()
        self.request()

    def request(self, target=None):
        if self.pending:
            return
        self.target = target
        self.pending = self.task.display_command("switch_display" if target is not None else "read_displays", target)
        self.rows.set_sensitive(False)
        self.reload.set_sensitive(not self.pending)
        self.status.set_text(("正在切换…" if target is not None else "正在读取…") if self.pending else "显示器请求未发出")
        self.status.show()

    def receive(self, event):
        if event.get("control_id") != self.pending:
            return
        self.pending = None
        if event["status"] == 200 and self.target is not None:
            self.destroy()
            return
        for row in self.rows.get_children():
            row.destroy()
        self.outputs.clear()
        current = None
        for output in event["displays"]:
            identity = output["id"]
            row = Gtk.Button(relief=Gtk.ReliefStyle.NONE)
            layout = Gtk.Box(spacing=12)
            layout.set_border_width(6)
            layout.pack_start(Gtk.Image.new_from_icon_name("video-display-symbolic", Gtk.IconSize.DND), False, False, 0)
            captions = column(2)
            captions.pack_start(label(output["name"], bold=True), False, False, 0)
            size = f'{output["width"]} × {output["height"]}'
            captions.pack_start(label(size, dim=True), False, False, 0)
            layout.pack_start(captions, True, True, 0)
            if output["current"]:
                current = row
                layout.pack_end(Gtk.Image.new_from_icon_name("object-select-symbolic", Gtk.IconSize.BUTTON), False, False, 0)
            row.get_accessible().set_name(f'{output["name"]}，{size}' + ("，当前显示器" if output["current"] else ""))
            row.connect("clicked", lambda _, item=output: self.destroy() if item["current"] else self.request(item["id"]))
            row.add(layout)
            self.rows.pack_start(row, False, False, 0)
            self.outputs[identity] = row
        errors = {401: "设备配对已失效", 404: "所选显示器已断开", 408: "未能确认切换结果",
                  409: "显示状态已改变，请刷新", 501: "当前主机不支持安全切屏"}
        self.status.set_text("" if event["status"] == 200 else errors.get(event["status"], "无法核实显示器，请刷新"))
        self.status.set_visible(bool(self.status.get_text()))
        self.rows.set_sensitive(True)
        self.rows.show_all()
        self.reload.set_sensitive(True)
        (current or self.reload).grab_focus()
