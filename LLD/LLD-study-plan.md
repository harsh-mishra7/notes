# LLD Study Plan (crux only)

**Goal:** understand the basics of Low-Level Design, learn the design patterns that come up most, then solve 2–3 classic problems.
**Format:** reading only, no videos.
**Pace:** about 12 sessions of 60–90 minutes each. Merge or split sessions to fit your schedule.

**How to read:** for each topic, get the *intent* (what problem it solves), look at *one* example, and write 3–5 lines in your own words. Don't memorise UML, and don't read every variant.

---

## Phase 1: Basics (sessions 1–4)

### Session 1: What LLD is, and OOP refresher
- **LLD vs HLD:** HLD picks the services, databases and how they connect. LLD picks the classes, interfaces, how they relate, and the code inside one component.
  - https://www.geeksforgeeks.org/system-design/difference-between-high-level-design-and-low-level-design/
- **The 4 OOP pillars:** encapsulation, abstraction, inheritance, polymorphism.
  - https://www.freecodecamp.org/news/four-pillars-of-object-oriented-programming/
- **Interface vs abstract class:** know when you'd pick each (contract only vs. shared base code).

**Crux:** LLD = turning requirements into clean classes whose responsibilities don't overlap.

### Session 2: Class relationships and UML class diagrams
- **Relationships:** association, aggregation (has-a, can live on its own), composition (has-a, dies with its owner), inheritance (is-a), dependency (uses-a).
  - https://stackoverflow.com/questions/885937/what-is-the-difference-between-association-aggregation-and-composition
- **UML class diagrams:** only enough to sketch boxes, fields, methods and the arrow types.
  - https://www.visual-paradigm.com/guide/uml-unified-modeling-language/uml-class-diagram-tutorial/
- **Composition over inheritance:**
  - https://en.wikipedia.org/wiki/Composition_over_inheritance

**Crux:** in an interview you will draw a rough class diagram, so you need the arrows and has-a vs is-a, nothing more.

### Session 3: SOLID principles (the most important basics session)
- https://www.digitalocean.com/community/conceptual-articles/s-o-l-i-d-the-first-five-principles-of-object-oriented-design
  - **S**ingle Responsibility: a class has one reason to change.
  - **O**pen/Closed: add behaviour by adding code, not by editing existing code.
  - **L**iskov Substitution: a subclass must work anywhere its parent does.
  - **I**nterface Segregation: many small interfaces beat one fat one.
  - **D**ependency Inversion: depend on interfaces, not concrete classes.

**Crux:** most design patterns are SOLID applied to a recurring problem. Know one example of breaking and fixing each principle.

### Session 4: Other principles (light read, about 30 minutes)
- DRY: https://en.wikipedia.org/wiki/Don%27t_repeat_yourself
- KISS: https://en.wikipedia.org/wiki/KISS_principle
- YAGNI: https://en.wikipedia.org/wiki/You_aren%27t_gonna_need_it
- Coupling and cohesion: https://en.wikipedia.org/wiki/Coupling_(computer_programming) (read only the intro and the "Types of coupling" overview)

**Crux:** aim for low coupling and high cohesion. Every pattern later is a way to get there.

---

## Phase 2: Design patterns (sessions 5–9)

Main source: **Refactoring Guru**. For each pattern, read only **Intent → Problem → Solution → Applicability**. Skim "Structure", and look at the code in one language you know.

Legend: ⭐ = must know · ◦ = skim (know the intent in one line)

### Session 5: Pattern intro and creational patterns
- What a pattern is: https://refactoring.guru/design-patterns/what-is-pattern
- The 3 categories: https://refactoring.guru/design-patterns/classification
- ⭐ Singleton: https://refactoring.guru/design-patterns/singleton (also know why it's often called an anti-pattern, and how to make it thread-safe)
- ⭐ Factory Method: https://refactoring.guru/design-patterns/factory-method
- ⭐ Builder: https://refactoring.guru/design-patterns/builder
- ◦ Abstract Factory: https://refactoring.guru/design-patterns/abstract-factory

### Session 6: Structural patterns
- ⭐ Adapter: https://refactoring.guru/design-patterns/adapter
- ⭐ Decorator: https://refactoring.guru/design-patterns/decorator
- ⭐ Facade: https://refactoring.guru/design-patterns/facade
- ◦ Composite: https://refactoring.guru/design-patterns/composite
- ◦ Proxy: https://refactoring.guru/design-patterns/proxy

### Session 7: Behavioral patterns, part 1 (the ones that come up most in interviews)
- ⭐ Strategy: https://refactoring.guru/design-patterns/strategy
- ⭐ Observer: https://refactoring.guru/design-patterns/observer
- ⭐ State: https://refactoring.guru/design-patterns/state

### Session 8: Behavioral patterns, part 2
- ⭐ Command: https://refactoring.guru/design-patterns/command
- ◦ Chain of Responsibility: https://refactoring.guru/design-patterns/chain-of-responsibility
- ◦ Template Method: https://refactoring.guru/design-patterns/template-method

### Session 9: Revision, a one-page cheat sheet
Write one line per pattern: **"Use X when …"**. Then compare the pairs that are easy to confuse:
- Strategy vs State: the client picks the strategy, while a state changes itself.
- Decorator vs Proxy: a decorator adds behaviour, while a proxy controls access.
- Factory Method vs Abstract Factory: one product vs a family of related products.
- Adapter vs Facade: an adapter makes one interface fit another, while a facade simplifies a whole subsystem.

Full list for reference (skip the rest for now): https://refactoring.guru/design-patterns/catalog

**Skip for now:** Flyweight, Bridge, Memento, Visitor, Mediator, Iterator, Interpreter, Prototype. They come up rarely in interviews.

---

## Phase 3: Practice (sessions 10–12)

### How to approach any LLD question (use it every time)
1. **Clarify requirements:** list 4–6 core features and state what is out of scope.
2. **Find the entities:** the nouns become classes, the verbs become methods.
3. **Define relationships:** has-a vs is-a, and the multiplicity (1–1, 1–many).
4. **Draw a class diagram:** a rough sketch with key fields and methods.
5. **Write the interfaces first, then the core classes.**
6. **Apply patterns only where they fit naturally**, and say why.
7. **Handle edge cases and concurrency:** for example, two users booking the same spot.

Problem bank and reference solutions: https://github.com/ashishps1/awesome-low-level-design
Extra primer: https://github.com/prasadgujar/low-level-design-primer

### The questions (do them in this order)
| # | Problem | Patterns it exercises | Link |
|---|---------|-----------------------|------|
| 1 | Parking Lot | Strategy (pricing or spot allocation), Factory, Singleton | https://github.com/ashishps1/awesome-low-level-design/blob/main/problems/parking-lot.md |
| 2 | Vending Machine | State (main pattern), Strategy | https://github.com/ashishps1/awesome-low-level-design/blob/main/problems/vending-machine.md |
| 3 | Elevator System (optional) | State, Strategy (scheduling), Observer | https://github.com/ashishps1/awesome-low-level-design/blob/main/problems/elevator-system.md |

**Rule for practice:** try each problem for 45 minutes **on your own first** (requirements → diagram → code), *then* open the reference solution and compare.

---

## Progress checklist
- [ ] S1: What LLD is, OOP pillars
- [ ] S2: Relationships and UML
- [ ] S3: SOLID
- [ ] S4: DRY / KISS / YAGNI, coupling and cohesion
- [ ] S5: Creational patterns
- [ ] S6: Structural patterns
- [ ] S7: Behavioral patterns, part 1
- [ ] S8: Behavioral patterns, part 2
- [ ] S9: Pattern cheat sheet
- [ ] S10: Parking Lot
- [ ] S11: Vending Machine
- [ ] S12: Elevator System (optional)
