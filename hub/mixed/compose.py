"""Build the direct hub converter from the verified original."""
from pathlib import Path

HERE = Path(__file__).resolve().parent


def compose(original):
    event = '        async (event) => {'
    get = '      async convertGet(ep, key) {'
    report = '        if (id === config) return { ...clockState(b), ...receipt };'
    if any(original.count(hook) != 1 for hook in (event, get, report)) or "startLink(" in original:
        raise ValueError("Unexpected converter layout")
    source = original.replace(event, event + """
          if (event.type === "stop") stopLink(event.data.device);
          if (["start","deviceAnnounce"].includes(event.type)) startLink(event.data.device);
          if (event.type === "deviceAnnounce") clockChanged(event.data.device);""")
    source = source.replace(report, """        if (id === config && msg.type === "commandReport") clockChanged(msg.device);
""" + report)
    source = source.replace(get, """      async convertGet(ep, key, {device}) {
        startLink(device);""")
    return (HERE / "direct.mjs").read_text() + "\n" + source
