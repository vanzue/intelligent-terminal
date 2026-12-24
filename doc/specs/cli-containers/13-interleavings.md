# M0 appendix: bounded ordering and regression checks

[Verification plan](12-validation-and-proof.md) · [Transactions](09-state-machines.md)

Each lane below runs in order. Enumerate every merge of the lanes, once with
the proposed rule and again with one rule disabled. The negative controls
matter: a model that never reaches the race would also report zero failures.
These are counts of abstract histories, **not** failure probabilities or runs
of Terminal. For example, `read → save → signal → subscribe → park` loses the
question if the parent does not recheck the inbox when registering.

| Case | Histories | Counterexample when a rule is removed |
| --- | ---: | --- |
| First query | 3 | 1 lost reply without deferred delivery |
| Two ordered replies versus writer opening, activation and retirement | 30 | 8 premature handoffs if opening permits writes; 24 violations if late work can revive a retired writer |
| Duplicate launch and one expiry attempt | 630 | 360 duplicate launches with separate check and claim; 12 if a missing record can be reused |
| Two attaches, one old callback and close | 4,480 | 2,464 invalid claims without atomic reservation; 768 late commits; 168 stale writes; 768 wrong destinations if swapped; 768 missing publications if dropped |
| Approved window destroyed and replaced | 12 | 2 wrong bindings when checking only the numeric window ID |
| Two notifications for one ready continuation and Stop | 140 | 38 wakes after Stop without recheck; 12 duplicate wakes without consumption |
| One question and one waiter | 10 | 1 missed question without recheck |
| Two answers | 6 | 4 double resolutions without atomic commitment |
| S2–S3: delayed input versus attach and detach or abort | 16 | 4 stale writes without interval validation; 4 writes during a claim; 3 false rejections after abort |
| S4/S6: five outcomes, a duplicate, a question and Stop | 10,080 | 1,860 early wakes counting packets; 3,180 counting a question; 1,620 missed wakes counting only successes; 8,460 wakes ignoring Stop; 8,460 incomplete collections if Stop discards later results |
| S5: delayed steer versus takeover, handback and detach | 12 | 4 stale steers after handback; 4 unintended releases of control on detach |
| S8: last window versus independent admission through release | 5 | 1 premature quit with late acquisition; 3 premature quits on seal; 5 leaked owners if receipts keep them alive |
| S9: two Show requests and a conversation switch | 630 | 300 wrong client sets without reservation; 140 stale publications without a final epoch check |

The first query alone cannot establish ordering. In `Q1 → open → Q2 → flush`,
writing directly as soon as the writer opens can send Q2 before the queued Q1.
The second model treats `flush` as the atomic handoff of the queued prefix to
the ready writer, **not** a blocking write or an acknowledgment from the child.
Retirement discards unissued replies for this incarnation; the native test must
also verify failure reporting. Check every prefix, not just the final count.

For the view case, the old view has already detached. Each candidate may
succeed or fail placement independently (four outcomes for each of 1,120
orders). Close retires the connection. The old exclusivity check accepted a
mutation swapping A and B. Compare the actual destination with the winning
request **at every step**, not just at the end when close has cleared both.
Separately, replace the approved window with the same or a different number
at each possible point relative to claim and commit. The wake case starts with
a preauthorized idle continuation; `start` is the last reversible boundary.

The last five rows compose events from the [scenario walkthroughs](15-scenario-walkthroughs.md).
The group check has eight events: two ordered reports for A, a question before
D's failure, successes B, C and E, and parent Stop. There are `8! / (2! × 2!)`
orders. An eligible human answers the question independently. The parent is
idle; the last distinct disposition and its scheduling decision are one step
here. The separate two-notification model above splits scheduling into steps.
The lifetime case assumes a healthy fallback, no other keep-alive reason and
no required source lost on window close. In the Show case both requests are for
the same verified worker and presentation scope, with no initial local client.
The first claimant proceeds and the second gets busy. The switch invalidates
the original selection; we count clients launched and views published, not
whether a previously published view stays open. This is not an OpenCode test.

Three additional, fixed scenario sets check [design review findings](14-design-resolutions.md).
They are not extra thread schedules:

| Case | Scenarios | Expected failures under each mutation |
| --- | ---: | --- |
| DC-03: alternate-screen shrink and second admission | 6 | 5 early refunds; 6 missed refunds after release |
| DC-04: execution reply lost with `wtcli` after handoff | 4 | 4 duplicate starts if the new invocation allocates a fresh request; 2 if only missing records are recreated |
| DC-07: staged output at end of stream | 8 | 4 lost tails if sealing first; 6 false complete reports if all endings count as clean |

## M1.2c handoff: split the shutdown steps

The M0 lifetime check treated release and quit as one step. The native owner
can release its last charge on a worker. For [ordinary and explicit quit](08-system-architecture.md#three-shutdown-paths-to-qualify-in-m12c),
check two additional models before integrating the window manager:

| Case | Histories | Counterexample when a rule is removed |
| --- | ---: | --- |
| Last window, release A and admission B, with or without reopening | 270 | 8 premature quits on a stale count; 138 ignoring windows; 29 missed quits without rechecks; 34 late admissions; 167 stale routing hosts |
| Confirmation, duplicate Quit, decision and competing work | 120 | 120 bypasses on duplicate; 60 admissions during confirmation; 6 admissions not restored on cancel; 19 early quits; 6 missed retirements of B |

Start with one window and a charge for A. Only a release to zero schedules a
recheck. `last → releaseA → reserveB → notifyA` must leave B running; a notice
is not permission to quit. Check the route separately from the window count.
Assume a healthy local recovery path, no other keep-alive and eventual dispatch.
In the explicit case the window remains open. Confirmation includes all work
admitted before the prompt and still held at the decision. Release can also
happen naturally. A cancelled request must restore admission without retiring
anything. The explicit model folds the last release and its recheck together.

## Owner-only bind experiment: retention and stale tickets

A finalized terminal is already reserved by A. Race a pressure sweep (selection
then retirement) and the original retention deadline against A's delayed abort,
A's claim deadline and B's subsequent claim, commit and detach. B's own claim
deadline is beyond the end of this trace. A dispatcher may execute selection
and retirement together; splitting them tests the stronger rule that the
candidate list alone never authorizes retirement.

Across 840 histories, removing ticket equality causes 108 invalid releases;
admitting past retention causes 294 errors. Omitting the pin recheck permits
72 invalid retirements. Hiding pinned content at the original deadline fails
456 histories. Renewing retention on detach fails 316, and not advancing the
view generation fails 474. These results concern a single owner record, not
control construction, layout staging or input authorization.

## Reproduce

Run the following self-contained block with Python 3.10+ and assertions enabled.
It needs no repository imports, files or Windows APIs. The M0 baseline covers
**16,054** guarded histories and **18** fixed scenarios. Shutdown checks add
**390** histories and the owner pin check adds **840**, for **17,284** in all.
Check the expected mutation counts separately.

```python
from itertools import product


def merge(*lanes):
    if not any(lanes):
        yield ()
    for i, lane in enumerate(lanes):
        if lane:
            remaining = lanes[:i] + (lane[1:],) + lanes[i + 1:]
            for tail in merge(*remaining):
                yield (lane[0],) + tail


def check(name, cases, valid, expected, **mutants):
    cases = list(cases)
    assert len(cases) == expected
    for fault, count in [('none', 0), *mutants.items()]:
        bad = [t for t in cases if not valid(t, fault)]
        assert len(bad) == count, (name, fault, len(bad), bad[:1])
    print(name, expected, 'OK')


def startup(t, fault):
    ready = pending = False
    sent = 0
    for step in t:
        if step == 'ready':
            ready = True
            sent += pending
        if step == 'reply':
            sent += ready
            pending = not ready and fault != 'drop'
    return sent == 1


check('startup', merge(['parse', 'reply'], ['ready']), startup, 3, drop=1)


def replies(t, fault):
    phase, pending, handed = 'cold', [], []
    for i, step in enumerate(t):
        if step == 'retire':
            phase = 'retired'
            pending.clear()
        elif phase == 'retired' and fault != 'revive':
            continue
        elif step == 'open':
            phase = 'opening'
        elif step == 'flush':
            handed.extend(pending)
            pending.clear()
            phase = 'ready'
        elif phase == 'ready' or (fault == 'early' and phase == 'opening'):
            handed.append(step)
        else:
            pending.append(step)
        prefix = t[:min(i + 1, t.index('retire'))]
        expected = [s for s in prefix if s in ('Q1', 'Q2')] if 'flush' in prefix else []
        if handed != expected:
            return False
    return phase == 'retired' and not pending


check('reply order', merge(['Q1', 'Q2'], ['open', 'flush'], ['retire']),
      replies, 30, early=8, revive=24)


def lane(actor, steps):
    return [(actor, step) for step in steps.split()]


def launch(t, fault):
    state, starts = 'issued', 0
    seen, won = {}, {}
    for who, step in t:
        free = state == 'issued' or (fault == 'reuse' and state == 'expired')
        if step == 'read':
            seen[who] = free
        elif step == 'claim':
            won[who] = seen[who] if fault == 'split' else free
            if won[who]:
                state = 'claimed'
        elif step == 'create' and won[who]:
            starts += 1
        elif step == 'finish' and won[who]:
            state = 'finished'
        elif step == 'expire' and state == 'finished':
            state = 'expired'
    return starts == 1


request = 'read claim create finish'
check('launch', merge(lane('A', request), lane('B', request), lane('GC', 'expire')),
      launch, 630, split=360, reuse=12)


def view(case, fault):
    trace, placement = case
    seen, won = {}, {}
    claims, installed = set(), set()
    expected = set()
    live = True
    for who, step in trace:
        free = live and not claims and not installed
        if step == 'probe':
            seen[who] = free
        elif step == 'claim':
            won[who] = seen[who] if fault == 'split' else free
            if won[who]:
                claims.add(who)
        elif step == 'finish' and won[who]:
            current = live and who in claims
            claims.discard(who)
            if placement[who] and current:
                expected.add(who)
            if placement[who] and (current or fault == 'late') and fault != 'drop':
                destination = {'A': 'B', 'B': 'A'}[who] if fault == 'swap' else who
                installed.add(destination)
        elif step == 'close':
            live = False
            claims.clear()
            installed.clear()
            expected.clear()
        elif step == 'callback' and installed:
            if who in installed or fault == 'connection_only':
                return False  # an operation from the old view was applied
        if installed != expected or len(claims) + len(installed) > int(live):
            return False
    return not claims


attach = 'probe claim finish'
views = ((t, dict(zip('AB', outcomes))) for outcomes in product([False, True], repeat=2)
         for t in merge(lane('A', attach), lane('B', attach),
                        lane('old', 'callback'), lane('owner', 'close')))
check('view', views, view, 4480, split=2464, late=768, connection_only=168,
      swap=768, drop=768)


def pin(t, fault):
    # A is holding a claim at entry. B only requests after A's deadline.
    slot, live, expired, selected = 'A', True, False, False
    admitted, generation = False, 1
    for i, event in enumerate(t):
        if event == 'expireA' and slot == 'A':
            slot = None
        elif event == 'abortA':
            if slot == 'A' or (slot == 'B' and fault == 'any_ticket'):
                slot = None
        elif event == 'claimB':
            admitted = live and not expired
            if admitted or (live and fault == 'late_admit'):
                slot = 'B'
        elif event == 'commitB' and admitted:
            if not live or slot != 'B':
                return False
            slot = 'view'
            generation += 1
        elif event == 'detachB' and admitted:
            if not live or slot != 'view':
                return False
            slot = None
            generation += fault != 'reuse_generation'
            if fault == 'renew':
                expired = False
        elif event == 'ttl':
            expired = True
        elif event == 'select':
            selected = live and slot is None
        elif event == 'retire' and selected:
            if slot is None or fault == 'stale_selection':
                if slot is not None:
                    return False
                live = False
        # Derive the expected pins from events, not from the slot under test.
        prefix = t[:i + 1]
        b = admitted and 'detachB' not in prefix
        a = 'expireA' not in prefix and 'abortA' not in prefix
        visible = live and (not expired or (slot is not None and fault != 'hide_pin'))
        if visible != (live and ('ttl' not in prefix or a or b)):
            return False
        if (slot is not None) != (a or b):
            return False
        if admitted and 'detachB' in prefix and generation != 3:
            return False
    return True


pins = merge(['expireA', 'claimB', 'commitB', 'detachB'], ['abortA'],
             ['select', 'retire'], ['ttl'])
check('pin', pins, pin, 840, any_ticket=108, late_admit=294, stale_selection=72,
      hide_pin=456, renew=316, reuse_generation=474)


def window(case, fault):
    trace, new_number = case
    approved = current = (2, 'original')  # captured before the approval wait
    claimed = False
    for step in trace:
        if step == 'destroy':
            current = None
        elif step == 'replace':
            current = (new_number, 'replacement')
        else:
            same = current == approved
            if fault == 'number_only':
                same = current is not None and current[0] == approved[0]
            if step == 'claim':
                claimed = same
            elif step == 'commit':
                actual = current if claimed and same else None
                if actual != (approved if current == approved else None):
                    return False
    return True


windows = product(merge(['claim', 'commit'], ['destroy', 'replace']), [2, 3])
check('window', windows, window, 12, number_only=2)


def wake(t, fault):
    seen, queued = {}, {}
    stopped, starts = False, 0
    for who, step in t:
        if step == 'stop':
            stopped = True
        elif step == 'read':
            seen[who] = not stopped and not starts
        elif step == 'queue':
            queued[who] = seen[who] and not stopped and not starts
        elif step == 'start' and queued[who]:
            if (not stopped or fault == 'late') and (not starts or fault == 'reuse'):
                if stopped:
                    return False
                starts += 1
    first = next(step for _, step in t if step in ('start', 'stop'))
    return starts == int(first == 'start')


notice = 'read queue start'
check('wake', merge(lane('A', notice), lane('B', notice), lane('owner', 'stop')),
      wake, 140, late=38, reuse=12)


def wait(t, fault):
    inbox = subscribed = observed = notified = complete = False
    for step in t:
        if step == 'read':
            observed = inbox
        elif step == 'subscribe':
            subscribed = True
            if fault != 'gap':
                observed |= inbox
        elif step == 'park':
            complete = observed or notified
        elif step == 'save':
            inbox = True
        elif step == 'signal' and subscribed:
            notified = complete = True
    return complete


check('wait', merge(['read', 'subscribe', 'park'], ['save', 'signal']), wait, 10, gap=1)


def answer(t, fault):
    eligible, resumes = {}, 0
    for who, step in t:
        if step == 'check':
            eligible[who] = not resumes
        elif eligible[who] and (not resumes or fault == 'split'):
            resumes += 1
    return resumes == 1


check('answer', merge(lane('human', 'check commit'), lane('parent', 'check commit')),
      answer, 6, split=4)


def input_interval(t, fault):
    # Input selected in the initial unbound interval, before approval.
    generation = 0
    bound = claimed = False
    for step in t:
        if step == 'claim':
            claimed = True
        elif step == 'abort':
            claimed = False
            generation += fault == 'abort_invalidates'
        elif step in ('commit', 'detach'):
            claimed = False
            bound = step == 'commit'
            generation += 1
        elif step == 'apply':
            allowed = (not bound and (not claimed or fault == 'ignore_claim')
                       and (generation == 0 or fault == 'connection_only'))
            prior = t[:t.index('apply')]
            return allowed == ('claim' not in prior or 'abort' in prior)


intervals = (t for path in (['claim', 'commit', 'detach'], ['claim', 'abort'])
             for t in merge(path, ['approve', 'apply']))
check('input interval', intervals, input_interval, 16,
      connection_only=4, ignore_claim=4, abort_invalidates=3)


def group(t, fault):
    # One authorized all-settled continuation. Stop disarms it, not collection.
    results, wakes = {}, []
    stopped, reports, questions = False, 0, 0
    for i, event in enumerate(t):
        if event == 'stop':
            stopped = True
            continue
        if event == 'Q':
            questions += 1
        elif not (stopped and fault == 'drop_late'):
            results[event] = 'failed' if event == 'D' else 'success'
            reports += 1
        count = len(results)
        if fault == 'packets':
            count = reports
        elif fault == 'question':
            count += questions
        elif fault == 'success_only':
            count = sum(value == 'success' for value in results.values())
        if count >= 5 and not wakes and (not stopped or fault == 'ignore_stop'):
            wakes.append(i)
    # The oracle uses first occurrence per intended member, not the counter.
    ready = max(t.index(member) for member in 'ABCDE')
    expected = dict.fromkeys('ABCE', 'success') | {'D': 'failed'}
    return results == expected and wakes == ([ready] if ready < t.index('stop') else [])


reports = merge(['A', 'A'], ['B'], ['C'], ['Q', 'D'], ['E'], ['stop'])
check('group', reports, group, 10080, packets=1860, question=3180,
      success_only=1620, ignore_stop=8460, drop_late=8460)


def takeover(t, fault):
    # One automated steer selected before these events; the run never changes.
    generation, manual = 0, False
    for i, step in enumerate(t):
        if step in ('take', 'back'):
            generation += 1
            manual = step == 'take'
        elif step == 'detach' and fault == 'detach_releases':
            manual = False
        elif step == 'apply':
            delivered = not manual and (generation == 0 or fault == 'run_only')
            if delivered != (i < t.index('take')):
                return False
        if manual != (t.index('take') <= i < t.index('back')):
            return False
    return True


check('takeover', merge(['take', 'back'], ['apply'], ['detach']), takeover, 12,
      run_only=4, detach_releases=4)


def lifetime(t, fault):
    window = alive = True
    held = False
    starts = 0
    for i, step in enumerate(t):
        if step == 'last':
            window = False
        elif step == 'admit' and alive:
            held = fault != 'late_pin'
        elif step == 'create' and alive:
            held = True
            starts += 1
        elif step == 'release' or (step == 'seal' and fault == 'free_on_seal'):
            held = False
        if not window and not held and fault != 'receipt_pin':
            alive = False
        # Last-window shutdown wins only if admission has not happened yet.
        quit_at = 0 if t[0] == 'last' else max(t.index('last'), t.index('release'))
        if alive != (i < quit_at):
            return False
    return starts == int(t[0] == 'admit')


check('lifetime', merge(['admit', 'create', 'seal', 'release'], ['last']),
      lifetime, 5, late_pin=1, free_on_seal=3, receipt_pin=5)


def show(t, fault):
    current = True
    winners, clients, verified, published = set(), set(), set(), set()
    for who, step in t:
        if step == 'switch':
            current = False
        elif step == 'choose' and current:
            if not winners or (fault == 'no_reservation' and not verified):
                winners.add(who)
        elif step == 'launch' and current and who in winners:
            clients.add(who)
        elif step == 'verify' and current and who in clients:
            verified.add(who)
        elif step == 'show' and who in verified and (current or fault == 'skip_recheck'):
            published.add(who)
    first = next(who for who, step in t if step == 'choose')
    switch = t.index(('user', 'switch'))
    expected_clients = {first} if t.index((first, 'launch')) < switch else set()
    expected_views = {first} if t.index((first, 'show')) < switch else set()
    return clients == expected_clients and published == expected_views


steps = 'choose launch verify show'
check('show', merge(lane('A', steps), lane('B', steps), lane('user', 'switch')),
      show, 630, no_reservation=300, skip_recheck=140)


def admission(case, fault):
    # 40 rows, 10,000 history. Main resize is deferred until leaving alt.
    smaller, second = case
    cap = 16_777_216
    old_main, old_alt = 1000 * 10040, 1000 * 40
    future_main, new_alt = smaller * 10040, smaller * 40
    ledger = old_main + old_alt + future_main + new_alt
    assert ledger <= cap  # includes transient overlap during alternate resize
    ledger -= old_alt
    if fault == 'early':
        ledger -= old_main
    demand = second * 10080
    during = ledger + demand <= cap
    if fault not in ('early', 'leak'):
        ledger -= old_main
    # Independent probe of the same demand after reflow, not a second charge.
    after = ledger + demand <= cap
    only_case_that_fits_during_reflow = (smaller, second) == (100, 300)
    return (during == only_case_that_fits_during_reflow and after
            and ledger == smaller * 10080)


check('admission', product([100, 500], [300, 800, 1000]), admission, 6,
      early=5, leak=6)


def retry(outcome, fault):
    # One handoff already happened. Only the logical caller survives wtcli.
    saved = None if fault == 'transport_only' else 'R1'
    records = {'R1': outcome} if outcome in ('pending', 'started') else {}
    starts = 1
    if saved is None or (fault == 'insert_on_miss' and saved not in records):
        saved = 'R2'
        records[saved] = 'issued'
    state = records.get(saved, 'unknown')
    if state == 'issued':
        starts += 1
    expected = 'unknown' if outcome in ('expired', 'owner lost') else outcome
    return starts == 1 and state == expected


check('retry', ['pending', 'started', 'expired', 'owner lost'], retry, 4,
      transport_only=4, insert_on_miss=2)


def drain(case, fault):
    ending, staged = case
    parsed = ['tail'] if not staged else []
    if staged and fault != 'seal_first':
        parsed.append('tail')
    complete = ending == 'eof' or fault == 'always_clean'
    return parsed == ['tail'] and complete == (ending == 'eof')


check('drain', product(['eof', 'error', 'cancel', 'partial UTF-8'], [True, False]),
      drain, 8, seal_first=4, always_clean=6)


def auto_quit(t, fault):
    held, notices = {'A'}, set()
    window = route = True
    committed = False
    for step in t:
        if step == 'reserve':
            if not committed or fault == 'late_admit':
                held.add('B')
        elif committed:
            continue  # No subsequent activation in this owner.
        elif step == 'last':
            window = False
            route = bool(held) and fault == 'keep_host'
            committed = not held
        elif step == 'open':
            window = route = True
        elif step.startswith('release'):
            held.remove(step[-1])
            if not held:
                notices.add(step[-1])
        elif step[-1] in notices and fault != 'drop':
            committed = ((not held or fault == 'stale_count') and
                         (not window or fault == 'stale_window'))
        if route != window or (committed and (window or held)):
            return False
    return committed == (not window)


orders = (t for ui in (['last'], ['last', 'open'])
          for t in merge(ui, ['releaseA', 'notifyA'], ['reserve', 'releaseB', 'notifyB']))
check('auto quit', orders, auto_quit, 270, late_admit=34, keep_host=167,
      drop=29, stale_count=8, stale_window=138)


def explicit_quit(case, fault):
    t, confirm = case
    held, retired = {'A'}, set()
    pending = stopping = quit_posted = False
    for i, step in enumerate(t):
        if step == 'ask':
            pending = True
        elif step == 'again' and fault == 'bypass':
            quit_posted = True
        elif step == 'answer':
            pending = not confirm and fault == 'never_reopen'
            stopping = confirm
            if confirm:
                retired.update(held)
                if fault == 'forget_B':
                    retired.discard('B')
        elif step == 'reserve':
            admit = not stopping and (not pending or fault == 'no_freeze')
            if admit != (i < t.index('ask') or (not confirm and i > t.index('answer'))):
                return False
            if admit:
                held.add('B')
        elif step.startswith('release'):
            held.discard(step[-1])
        if stopping and (not held or fault == 'quit_early'):
            quit_posted = True
        if quit_posted != (confirm and i >= t.index('answer') and not held):
            return False
    expected = {r for r in 'AB' if t.index('release' + r) > t.index('answer')
                and (r == 'A' or t.index('reserve') < t.index('ask'))}
    return retired == (expected if confirm else set())


orders = merge(['ask', 'again', 'answer'], ['reserve', 'releaseB'], ['releaseA'])
check('explicit quit', product(orders, [False, True]), explicit_quit, 120,
      bypass=120, never_reopen=6, no_freeze=60, quit_early=19, forget_B=6)
```

The checks assume atomic steps. Replacement, lost replies, budget changes and
stream endings are abstract inputs, not simulated Windows APIs. The checks do
not establish atomicity of a real call, UI thread affinity, eventual delivery,
absence of deadlock or an exactly-once model invocation. If a proposed
implementation splits an atomic step, add that interleaving before relying on
the corresponding argument.
