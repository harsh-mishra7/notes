# Mock Interview Review: URL Shortener

| | |
|---|---|
| **Date** | 2026-10-28 |
| **Interviewer** | Harsh Mishra |
| **Interviewee** | Chaman Rathore |
| **Format** | Google Meet, Excalidraw screen share, ~63 min interview |
| **Recording** | `/home/harsh/url-shortner-interview.mp4` |
| **Transcript** | `/home/harsh/url-shortner-interview-transcript.txt` |

> Method note: audio was transcribed locally with Whisper and the screen share was sampled once a minute. Speaker labels are inferred from context and a few words are garbled. The recording continues for about 24 minutes after the interview with off-topic chat; trim it before sharing.

## Overall verdict

Chaman has the right instincts on structure and knows the standard building blocks, but he lost the interview on time and on precision. He spent a quarter of the session on arithmetic, never wrote a non-functional requirement, never drew the architecture, and made three conceptual errors about base62.

Harsh steered actively and probed well with "what if" constraints, but also gave away answers, endorsed a wrong estimate, shifted constraints midway, and let the diagram never happen.

## How the hour was spent

| Segment | Time | Minutes |
|---|---|---|
| Intros, screen share setup | 0:00 to 3:30 | 3.5 |
| Requirements clarification | 3:30 to 8:00 | 4.5 |
| Traffic estimation | 8:00 to 16:15 | 8 |
| Size and key-length estimation | 16:15 to 22:45 | 6.5 |
| API design and REST discussion | 22:45 to 29:30 | 6.5 |
| Database schema | 29:30 to 35:10 | 5.5 |
| Short-URL generation deep dive | 35:10 to 49:50 | 14.5 |
| High-level flow, spoken only | 49:50 to 51:25 | 1.5 |
| Scaling: sharding, replicas, app tier | 51:25 to 61:15 | 10 |
| Audio drop, wrap-up, feedback | 61:15 to 63:15 | 2 |

- The whiteboard heading "Non functional Req:" was written at minute 5 and stayed empty to the end.
- The high-level architecture was requested four times, at 31:44, 45:06, 47:00 and 49:46, and was never drawn.
- Everything on the board is text, a schema sketch, and the Snowflake bit layout.

## Chaman as the interviewee

### What went well

- Opened correctly: restated the problem, split it into create and redirect, and asked for traffic, read/write ratio, URL length, retention and the character set.
- Got the alphabet right, 62 characters, and framed the keyspace as 62^8.
- Hash with rehash on collision was a correct first design. Spotted the real weakness of auto-increment in a distributed setup and knew the multi-master stepped-counter fix.
- Raised a cache for hot redirects unprompted, knew the replication-lag problem for read-after-create, and knew app servers scale horizontally because they are stateless.
- Pushed back with a reason on the microservices question, which is the right behaviour even though he later dropped it.

### What he got wrong

1. **Traffic arithmetic.** 500 million per month became 1.44 million writes per second on the board; the real figure is about 190 per second. The second attempt gave 2 writes per second. It took until 16:00 to land on 200 writes and 20k reads per second. Memorise: a month is about 2.5 million seconds, a day is about 10^5 seconds.
2. **No non-functional requirements.** Availability of redirects, latency under 100 ms, durability, unpredictable short codes and eventual consistency were never stated, so nothing later could be justified against them.
3. **Did not finish the size estimate himself.** Asked the interviewer whether 62^8 was enough instead of computing it. It is about 2 x 10^14 keys against 6 billion URLs a year, so even 7 characters would do. Storage was handed over as 10 TB rather than derived.
4. **API shape.** A verb in the path (`/api/create`) and 204 for creation, corrected to 201 by the interviewer. No request or response bodies, no auth, no custom alias or expiry parameters.
5. **301 versus 302 never came up.** 301 lets browsers cache the redirect and cuts load; 302 keeps every click on the servers for analytics. This trade-off is expected in every URL-shortener interview.
6. **Base62 confusions, three of them.**
   - Repeatedly said base64, which includes `/` and `+` and is not URL-safe.
   - Claimed base62 hides sequential IDs. It does not: it is a reversible radix change, so consecutive IDs give consecutive codes and anyone can enumerate every URL.
   - At 50:44 claimed two different IDs could encode to the same string. An encoding is a bijection and cannot collide.
7. **Snowflake misapplied.** Proposed it "if collisions are allowed", but Snowflake is a no-collision scheme. Then said a 64-bit ID fits in 8 characters; it needs 11 base62 characters, since 8 characters hold only about 47 bits. The bit split was also fumbled; the standard is 41 timestamp, 5 datacenter, 5 machine, 12 sequence.
8. **Missed the counter-service answer.** On the Redis counter hint, the expected reply was a central `INCR` with range allocation (each app server grabs a block of 1000 IDs) plus replication for the counter, or ZooKeeper-assigned ranges, or a pre-generated key service.
9. **Sharding without a shard key.** Defined sharding but never said what to shard on. Every lookup here is by short code, so hash the code or range on the ID, and route reads accordingly.
10. **Read replicas are not high availability.** The question was shard 1 going offline. Replicas scale reads; availability of writes needs primary failover and leader election.
11. **Cache with no design.** No cache-aside pattern, no eviction policy, no sizing. 20k reads per second is about 1.7 billion a day; caching the hot 20 percent is roughly 50 GB, which decides whether one Redis node suffices.
12. **No diagram.** Described the flow verbally at 49:50 and never drew client, load balancer, stateless app tier, cache, sharded database with replicas, and the ID service. The diagram is the core artifact of this interview.
13. **Flipped under mild pressure.** Gave a sound reason against separate microservices, heard "don't think it's less", and reversed with no new argument. Separate read and write services is defensible precisely because of the 100:1 ratio, but it should be argued either way.
14. **Whiteboard time sink.** Long silences at 3:56, 21:17, 23:35 and 40:29 were spent choosing fonts and aligning boxes. Text first, shapes only where they add meaning.
15. **Closing.** "We went off topic a lot" puts the blame on the interviewer. "I spent too long on estimation" is the stronger, and truer, framing.

### How to improve

- Run a fixed clock: requirements 5 min, estimation 5, API and data model 5, diagram 10, deep dives 20, wrap-up 5. Say the plan out loud at the start.
- Draw the five-box architecture before any deep dive, then zoom in. Deep dives without a diagram read as rambling.
- Keep an estimation cheat sheet in mind: seconds per day and month, bytes per character, powers of two and ten, the 80/20 cache rule.
- Learn the ID-generation menu as a comparison table: hash plus collision check, central counter with ranges, pre-generated key service, Snowflake. Know the predictability fix for counters: add random bits, apply a bijective shuffle (Hashids, a Feistel round), or use random pre-generated keys.
- Learn the redirect trade-off, SQL versus NoSQL for a key-value workload, shard keys, replication plus failover, and cache sizing.
- When the interviewer pushes, respond with a reason or a trade-off, not a reversal.

## Harsh as the interviewer

### What went well

- Clear opening framing and a prompt to start with functional and non-functional requirements.
- Supplied numbers quickly when asked and used constraint-based probes well: one instance holds 1 TB, a replica serves 500 reads per second, an app server serves 1000, shard 1 goes down. That style exposes reasoning rather than recall.
- Eventually caught the estimation error, gave hints when the candidate was stuck, and asked good follow-ups on REST conventions, same versus separate databases, and deletion.
- Closed with a two-way feedback exchange and agreed on more iterations.

### What to fix

1. **Time-boxing.** Estimation ran 15 minutes before the interviewer intervened by skipping it. Steering time is the interviewer's job. Cut it at 5 minutes with "take 200 writes and 20k reads, move on".
2. **Endorsed the wrong number.** At 11:07 the candidate was told to round to 10^6 writes and 10^8 reads per second, four orders of magnitude off, then at 13:25 the calculation was called "way off the charts". Work out the expected answers to the prompt before the session.
3. **Giving answers mid-interview.** "Just name it /urls", "it's 201", "why not auto-increment", "store the counter in Redis", "have you heard about sharding, maybe that is the term you are looking for". Each one erased a data point. Ask an open question, note the gap, and teach in the debrief.
4. **Shifting constraints.** "There must be no collision at all" became "no, we can have collisions". "Assume SQL" skipped the SQL versus NoSQL justification. "Remove Redis for the sake of constraint" came right after a good point. Candidates cannot design against a moving target.
5. **The diagram never happened.** Four requests, zero drawings. After the second request, stop the conversation: "Draw the boxes now, we will come back to ID generation."
6. **Accepted wrong claims.** The base62 predictability argument, the encoding-collision claim, and the Snowflake-fits-in-8-characters claim all passed. Even in a mock, say "I disagree, we will revisit" so the debrief can cover it.
7. **Coverage gaps.** No probe on 301 versus 302, cache policy, SQL versus NoSQL, shard key, rate limiting and abuse, expiry and cleanup, analytics, or custom aliases. Non-functional requirements were never prompted after the opening line.
8. **Tone.** "First tell me the table", "no, no, no, I already told you", "are you deriving anything", "you have the requirements". Pressure like this makes candidates freeze rather than think, and it skews what can be observed.
9. **Candidate did not drive.** Every transition was dictated, often with "make it quick, just tell me". Try "what do you want to tackle next" and intervene only on drift.
10. **Logistics.** Audio broke four times and the interview ended on a Wi-Fi drop rather than a wrap-up. Use a wired connection, reserve the last 5 minutes for a summary, and stop the recording after the debrief.

### How to improve

- Bring a one-page plan: agenda with minutes, pre-computed numbers, 8 to 10 probes ordered by priority, and a rubric with four or five dimensions (requirements, estimation, design, depth, communication).
- Keep hints open-ended and escalating: "what alternatives avoid collisions entirely" before "auto-increment".
- Track time on screen and announce transitions: "two minutes left on estimation".
- Write down every wrong claim during the session and give a structured debrief: three strengths, three gaps, three action items for next time.
- Aim for the candidate speaking about 70 percent of the time. The interviewer's share here was unusually high because of the lectures and corrections.

## Checklist for the next session

- [ ] Interviewer: agenda with time boxes, pre-computed numbers, probe list, rubric
- [ ] Candidate: state non-functional requirements before estimation
- [ ] Candidate: estimation finished within 5 minutes
- [ ] Candidate: five-box architecture drawn before any deep dive
- [ ] Both: 301 vs 302, cache design, SQL vs NoSQL, shard key, failover, ID service covered
- [ ] Both: wired connection, last 5 minutes reserved for summary and debrief
