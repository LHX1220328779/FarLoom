"""Read only known FarLoom accessibility captions, never editable contents."""
import json
import re
import sys
import time

BUTTONS={'连接':'connect','断开':'disconnect','断开远控':'disconnect','确认断开':'disconnect_confirm',
 '应用':'apply','应用画质':'quality_apply','允许控制本机':'host_access','临时授权码':'temporary_mode',
 '永久授权码':'permanent_mode','返回远控':'return_viewer','查看连接状态':'open_statistics',
 '自动码率':'automatic_bitrate','取消':'cancel','重新读取':'refresh_state'}
ERRORS={'设备或授权码不可用':'code_unavailable','设备离线':'host_offline','连接授权已过期':'grant_expired',
 '未能打开远程桌面':'viewer_failed','账号服务暂不可用':'directory_unavailable','未配置':'not_configured',
 '设备服务尚未配置':'device_service_not_configured','重新检查服务失败':'device_service_check_failed',
 '查看器组件路径或权限异常':'viewer_path_permissions','查看器组件缺失':'viewer_missing',
 '无法启动原生查看器':'viewer_start_failed',
 '连接未完成':'connection_incomplete','请检查设备与服务状态':'check_device_service_state',
 '重新填写临时授权码':'temporary_code_reentry_requested',
 '连接失败':'connection_failed','不可达':'unreachable','超时':'timeout','错误':'ui_error'}
ERROR_TEXT_ROLES=('label','static','alert','status bar','paragraph','text','heading','link')


def error_codes(role,name):
    return [code for needle,code in ERRORS.items() if needle in name] if role in ERROR_TEXT_ROLES else []


def emit(kind,**fields):
    print(json.dumps({'kind':kind,'utc_ns':time.time_ns(),'monotonic_ns':time.monotonic_ns(),**fields},ensure_ascii=False),flush=True)


def main():
    try:
        import gi
        gi.require_version('Atspi','2.0')
        from gi.repository import Atspi,GLib
    except (ImportError,ValueError):emit('ui_unavailable',reason='atspi_not_installed');return
    Atspi.set_timeout(250,500)
    previous=None
    def owned(obj):
        try:return obj.get_application().get_name()=='farloom-workbench'
        except Exception:return False
    def event(row,*unused):
        try:
            if not owned(row.source):return
            role=row.source.get_role_name()
            if role not in ('push button','radio button','check box','toggle button'):return
            name=row.source.get_name()
            if name not in BUTTONS:return
            if row.detail1 and row.type.endswith((':pressed',':checked',':focused')):
                emit('ui_semantic',action=BUTTONS[name],state_event=row.type,
                     evidence='accessibility_state_only_not_command_execution',execution=None)
        except Exception:pass
    listener=Atspi.EventListener.new(event)
    for name in ('object:state-changed:pressed','object:state-changed:checked','object:state-changed:focused'):listener.register(name)
    def sample():
        nonlocal previous
        try:
            desktop=Atspi.get_desktop(0);apps=[]
            for i in range(desktop.get_child_count()):
                a=desktop.get_child_at_index(i)
                if a.get_name()=='farloom-workbench':apps.append(a)
            state={'available':bool(apps),'errors':[],'checked_presets':[],'metrics':[],
                   'connect_enabled':None,'disconnect_visible':False,'command_execution':None,
                   'probe_revision':'inapp-launch-errors-01'}
            queue=list(apps);seen=0
            while queue and seen<400:
                obj=queue.pop(0);seen+=1;role=obj.get_role_name();st=obj.get_state_set()
                if role=='password text' or st.contains(Atspi.StateType.EDITABLE):continue
                if st.contains(Atspi.StateType.SHOWING):
                    name=obj.get_name()
                    if name=='连接':state['connect_enabled']=st.contains(Atspi.StateType.ENABLED)
                    if name in ('断开远控','确认断开','断开'):state['disconnect_visible']=True
                    if role in ('radio button','check box','toggle button') and st.contains(Atspi.StateType.CHECKED):
                        if re.fullmatch(r'(1080P|2K|4K|(?:30|60|90|120) fps|(?:4|6|10|15|20|30|40|60|80) Mbps|自动码率)',name):state['checked_presets'].append(name)
                    for code in error_codes(role,name):
                        if code not in state['errors']:state['errors'].append(code)
                    if role in ('label','static','alert','status bar','paragraph','text'):
                        if re.fullmatch(r'(?:\d{1,4}(?:\.\d{1,3})?|—|--)\s*(?:fps|Mbps|%)',name):state['metrics'].append(name)
                        if re.fullmatch(r'(?:H264|HEVC|AV1) · (?:硬件|软件)',name):state['decoder_label']=name
                        target=re.fullmatch(r'主机编码目标 (\d{1,3}(?:\.\d{1,3})?) Mbps',name)
                        if target:state['host_confirmed_mbps']=float(target[1])
                for i in range(min(obj.get_child_count(),100)):queue.append(obj.get_child_at_index(i))
            state['scope']='Allowlisted visible accessibility state; unlabelled numeric metrics are not interpreted as content FPS.'
            if state!=previous:
                emit('ui_state_change',state=state)
                if state['errors'] and (not previous or state['errors']!=previous['errors']):emit('ui_error',codes=state['errors'])
                previous=state
        except Exception:emit('ui_unavailable',reason='atspi_read_failed')
        return True
    sample();GLib.timeout_add(1000,sample);Atspi.event_main()


if __name__=='__main__':main()
