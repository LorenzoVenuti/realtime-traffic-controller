#!/usr/bin/env python3
"""Build a self-contained, offline timing report from original CSV evidence.

No averages replace outliers: charts preserve each time bucket's maximum and
the exception table retains every missed/cancelled/resynchronized activation.
Unknown, missing or inconsistent evidence cannot become a green acceptance.
"""
import argparse
import bisect
import csv
import json
import math
from pathlib import Path

LEGACY_CONTRACTS = {
    "emergency_handler": (50000000, 100000000),
    "watchdog": (200000000, 200000000),
    "traci_gateway": (50000000, 100000000),
    "phase_planner": (500000000, 500000000),
}


def read_json(path):
    return json.loads(path.read_text()) if path.is_file() else {}


def percentile(values, proportion):
    ordered = sorted(values)
    return ordered[max(0, math.ceil(len(ordered) * proportion) - 1)] if ordered else 0


def compact(row, origin, deadline):
    integer = lambda key: int(row.get(key) or 0)
    release, start, end = (integer(key) for key in ("release_ns", "start_ns", "end_ns"))
    armed, previous = integer("sleep_enter_ns"), integer("previous_end_ns")
    return {"job": integer("job_seq"), "t": (release-origin)/1e9,
            "wake": (start-release)/1e6, "elapsed": (end-start)/1e6,
            "response": (end-release)/1e6,
            "cpu": integer("cpu_ns")/1e6 if row.get("cpu_ns") not in (None,"") else None,
            "simstep": integer("simstep_roundtrip_ns")/1e6 if row.get("simstep_roundtrip_ns") not in (None,"") else None,
            "deadline": deadline/1e6 if deadline else None,
            "miss": integer("miss"), "skips": integer("resynced_releases"),
            "cancelled": integer("cancelled_releases"),
            "sleep_entry_late": max(0,armed-release)/1e6 if armed else None,
            "sleep_margin": (release-armed)/1e6 if armed else None,
            "tail": (armed-previous)/1e6 if armed and previous else None}


def bucket_maxima(rows, duration, count=500):
    buckets = {}
    width = max(duration/count, 0.000001)
    for row in rows:
        bucket = int(row["t"]/width)
        if bucket not in buckets:
            buckets[bucket] = {"t": row["t"], "response": 0, "wake": 0, "cpu": None}
        for key in ("response", "wake", "cpu"):
            if row[key] is not None:
                buckets[bucket][key] = max(buckets[bucket][key] or 0, row[key])
    return [buckets[key] for key in sorted(buckets)]


def load_io_evidence(directory, issues):
    path = directory/'gateway_io.csv'
    if not path.is_file():
        return []
    with path.open() as stream:
        records = list(csv.DictReader(stream))
    output = []
    for row in records:
        start, end = int(row['start_ns']), int(row['end_ns'])
        status = int(row['result'])
        values = {key:int(row[key]) for key in ('wait_ns','send_ns','receive_ns',
                  'bytes_sent','bytes_received','wait_calls','send_calls','receive_calls')}
        measured = values['wait_ns']+values['send_ns']+values['receive_ns']
        if status not in (0,-1) or end < start or any(value < 0 for value in values.values()) or measured > end-start:
            issues.append('Timestamp o componenti I/O incoerenti')
            continue
        output.append({'start_ns':start,'end_ns':end,'result':status,
                       'wait':values['wait_ns']/1e6,'send':values['send_ns']/1e6,
                       'receive':values['receive_ns']/1e6,'other':(end-start-measured)/1e6,
                       **{key:values[key] for key in ('bytes_sent','bytes_received','wait_calls','send_calls','receive_calls')}})
    return sorted(output,key=lambda row:row['start_ns'])


def load_run(label, directory):
    directory = Path(directory).resolve()
    metadata = read_json(directory/"metadata.json")
    if not metadata and (directory/"status.json").is_file():
        metadata = read_json(directory.parent/"metadata.json")
    recorded_status = read_json(directory/"status.json")
    validation = read_json(directory/"validation.json")
    trace = read_json(directory/"trace-analysis.json")
    recovery = read_json(directory/"trace-recovery.json")
    complete = metadata.get("completed") is True
    if metadata.get("kind") in ("runtime","probe") and recovery.get("exit")==0 and recovery.get("measurement_complete") is True:
        complete = metadata.get("samples_collected")==metadata.get("samples_requested")
    result = {"label": label, "kind": metadata.get("kind", "controller"),
              "state": "incomplete", "tasks": [], "issues": [],
              "metadata": metadata, "validation": validation,
              "trace_recovery":recovery,
              "trace": {"lost_event_records":trace.get("lost_event_records"),
                        "activations":[{key:value for key,value in row.items() if key!="evidence"}
                                       for row in trace.get("activations",trace.get("misses",[]))]},
              "source": directory.as_uri(), "hard_rt_proven": False}
    if (directory/"probe.csv").is_file():
        result["kind"] = "probe"
        with (directory/"probe.csv").open() as stream:
            samples = list(csv.DictReader(stream))
        if not samples:
            result["issues"].append("Nessun campione disponibile")
            return result
        origin = int(samples[0]["target_ns"])
        period = int(metadata.get("period_ms", 50) * 1000000)
        if any(int(row["sample"]) != index or int(row["target_ns"]) != origin+index*period
               or int(row["lateness_ns"]) != max(0,int(row["woke_ns"])-int(row["target_ns"]))
               for index,row in enumerate(samples)):
            result["issues"].append("Sequenza o timestamp della sonda incoerenti")
        if metadata.get("samples_requested") is not None and len(samples)!=metadata["samples_requested"]:
            result["issues"].append("Campioni della sonda mancanti")
        rows = [{"job": int(row["sample"]), "t": (int(row["target_ns"])-origin)/1e9,
                 "wake": int(row["lateness_ns"])/1e6,
                 "response": int(row["lateness_ns"])/1e6, "elapsed": 0, "cpu": None,
                 "simstep": None, "deadline": None, "miss": 0, "skips": 0, "cancelled": 0,
                 "sleep_entry_late": max(0,int(row["armed_ns"])-int(row["target_ns"]))/1e6 if row.get("armed_ns") else None,
                 "sleep_margin": (int(row["target_ns"])-int(row["armed_ns"]))/1e6 if row.get("armed_ns") else None,
                 "tail": None} for row in samples]
        task = summarize("probe_wakeup",rows,None)
        task["reference_overruns"] = sum(row["wake"] > 100 for row in rows)
        task["late_sleep_entries"] = sum(row["sleep_entry_late"] is not None and row["sleep_entry_late"] > 0 for row in rows)
        result["tasks"] = [task]
        result["state"] = "diagnostic" if complete and not result["issues"] else "incomplete"
        result["duration_s"] = rows[-1]["t"] + period/1e9
        result["reason"] = "Misura del risveglio: non è una validazione del controller."
        result["csv"] = (directory/"probe.csv").as_uri()
        return result
    jobs_path = directory/"jobs.csv"
    if not jobs_path.is_file():
        result["reason"] = "Prova in corso o file dei job non disponibile."
        return result
    with jobs_path.open() as stream:
        records = list(csv.DictReader(stream))
    if not records:
        result["issues"].append("Il file dei job è vuoto")
        return result
    origin = min(int(row["release_ns"]) for row in records)
    io_records = load_io_evidence(directory,result['issues'])
    io_starts = [row['start_ns'] for row in io_records]
    matched_io = set()
    groups = {}
    scale = metadata.get("time_scale", 1)
    result["legacy_contract"] = not all(row.get("deadline_ns") and row.get("period_ns") for row in records)
    for row in records:
        task = row["task"]
        legacy_period, legacy_deadline = LEGACY_CONTRACTS.get(task,(0,0))
        period = int(row.get("period_ns") or legacy_period*scale)
        deadline = int(row.get("deadline_ns") or legacy_deadline*scale)
        if not period or not deadline:
            result["issues"].append("Contratto temporale sconosciuto: " + task)
        item = compact(row,origin,deadline)
        item['io'] = None
        if task == 'traci_gateway':
            position = bisect.bisect_left(io_starts,int(row['start_ns']))
            if position < len(io_records) and io_records[position]['start_ns'] <= int(row['end_ns']):
                io = io_records[position]
                if position in matched_io:
                    result['issues'].append('Misura I/O attribuita a più job')
                elif io['end_ns'] > int(row['end_ns']):
                    result['issues'].append('Misura I/O oltre la fine del job')
                else:
                    item['io'] = io
                    matched_io.add(position)
        previous = groups.setdefault(task,[])
        if not previous and item["job"]!=0:
            result["issues"].append("Prime attivazioni mancanti: " + task)
        if item["wake"] < 0 or item["elapsed"] < 0 or int(row["response_ns"]) != int(row["end_ns"])-int(row["release_ns"]):
            result["issues"].append("Timestamp incoerenti: " + task)
        if deadline and item["miss"] != int(int(row["end_ns"]) > int(row["release_ns"])+deadline):
            result["issues"].append("Contatore miss incoerente: " + task)
        if previous:
            prior = previous[-1]
            expected = (1+prior["skips"]+prior["cancelled"])*period/1e9
            if item["job"] != prior["job"]+1 or abs(item["t"]-prior["t"]-expected) > 1e-8:
                result["issues"].append("Release mancanti o non contabilizzate: " + task)
        previous.append(item)
    order = ["emergency_handler","traci_gateway","watchdog","phase_planner"]
    if len(matched_io) != len(io_records):
        result['issues'].append('Misure I/O senza un job corrispondente')
    result["tasks"] = [summarize(name,groups[name],groups[name][0]["deadline"])
                       for name in sorted(groups,key=lambda name:order.index(name) if name in order else len(order))]
    for task in result["tasks"]:
        profiled = {row["job"] for row in trace.get("activations",trace.get("misses",[])) if row["task"]==task["name"]}
        known = {row["job"] for row in task["exceptions"]}
        task["exceptions"] += [row for row in groups[task["name"]] if row["job"] in profiled-known]
        task["exceptions"].sort(key=lambda row:row["response"],reverse=True)
    result["duration_s"] = max((int(row["end_ns"])-origin)/1e9 for row in records)
    result["issues"] = sorted(set(result["issues"]))
    misses = sum(task["misses"] for task in result["tasks"])
    events_path = directory/"events.csv"
    failsafe = events_path.is_file() and "FAILSAFE " in events_path.read_text()
    if result["issues"]:
        result["state"] = "incomplete"
        result["reason"] = "I dati richiedono verifica; nessun esito positivo viene dedotto."
    elif misses or failsafe or any(row['result'] < 0 for row in io_records) or recorded_status.get("passed") is False or validation.get("passed") is False:
        result["state"] = "fail"
        result["reason"] = "Violazioni temporali, failsafe o verifica del percorso non superata."
    elif validation.get("passed") is True and metadata.get("completed") is True:
        result["state"] = "pass"
        result["reason"] = "Criteri della prova soddisfatti sul carico e sulla piattaforma registrati."
    elif result["kind"] == "runtime" and complete:
        result["state"] = "diagnostic"
        result["reason"] = "Infrastruttura periodica con job vuoti: nessuna logica dei semafori."
        if recovery:
            result["reason"] += " Esportazione della traccia recuperata; metadati originali conservati."
    else:
        result["state"] = "unverified"
        result["reason"] = "Nessun miss registrato; accettazione completa non documentata."
    if result["kind"] == "runtime" and result["state"] == "fail":
        result["reason"] = "Violazione con job vuoto: il percorso dei semafori non è coinvolto in questa misura."
    result["csv"] = jobs_path.as_uri()
    return result


def summarize(name, rows, deadline):
    duration = max(row["t"] for row in rows)
    worst = max(rows,key=lambda row:row["response"])
    exceptions = [row for row in rows if row["miss"] or row["skips"] or row["cancelled"]]
    if name == "probe_wakeup":
        exceptions = [row for row in rows if row["wake"] > 100 or (row["sleep_entry_late"] is not None and row["sleep_entry_late"] > 0)]
    return {"name": name, "jobs": len(rows), "deadline": deadline,
            "misses": sum(row["miss"] for row in rows),
            "skips": sum(row["skips"] for row in rows),
            "cancelled": sum(row["cancelled"] for row in rows),
            "max_response": worst["response"], "max_wake": max(row["wake"] for row in rows),
            "p99_response": percentile([row["response"] for row in rows],.99),
            "max_cpu": max((row["cpu"] for row in rows if row["cpu"] is not None),default=None), "worst": worst,
            "series": bucket_maxima(rows,duration),
            "exceptions": sorted(exceptions,key=lambda row:row["response"],reverse=True)}


def build_report(runs, output, checks=None):
    loaded = []
    for label,directory in runs:
        try:
            loaded.append(load_run(label,directory))
        except (OSError,ValueError,KeyError,TypeError) as error:
            loaded.append({"label":label,"kind":"unknown","state":"incomplete",
                           "tasks":[],"issues":["Dati non leggibili: "+str(error)],
                           "metadata":{},"validation":{},"source":Path(directory).resolve().as_uri(),
                           "reason":"La prova richiede verifica dei file originali.","hard_rt_proven":False})
    data = {"runs": loaded, "checks": checks or {}}
    template = Path(__file__).with_suffix(".html").read_text()
    payload = json.dumps(data,ensure_ascii=False,allow_nan=False).replace("<","\\u003c").replace(">","\\u003e").replace("&","\\u0026")
    output = Path(output)
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text(template.replace("__REPORT_DATA__",payload))
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run",action="append",required=True,metavar="LABEL=DIRECTORY")
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--checks",type=Path)
    args = parser.parse_args()
    runs = []
    for entry in args.run:
        label,separator,directory = entry.partition("=")
        if not separator or not label or not directory:
            parser.error("--run requires LABEL=DIRECTORY")
        runs.append((label,directory))
    data = build_report(runs,args.output,read_json(args.checks) if args.checks else None)
    print(json.dumps({"output":str(args.output),"runs":[{"label":run["label"],"state":run["state"]} for run in data["runs"]]},ensure_ascii=False))


if __name__ == "__main__":
    main()
