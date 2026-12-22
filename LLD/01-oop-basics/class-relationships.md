# Class Relationships in UML

## One-line difference

- **Dependency**: uses it for a moment.
- **Association**: keeps a reference to it.
- **Aggregation**: has it as a part, but the part can live on its own.
- **Composition**: owns it, and the part dies with the owner.
- **Inheritance**: is a kind of it.
- **Realization**: fulfils its contract (implements an interface).

The first four are about objects **using or holding** each other, and go from weakest to strongest. The last two are about **types**.

## The arrows

| Relationship | Phrase | Arrow | Line | Symbol sits at | In code |
|---|---|---|---|---|---|
| Dependency | uses-a | `A ..> B` | dashed, open arrow | the class being used | parameter or local variable |
| Association | knows-a | `A --> B` | solid, open arrow | the class being known | pointer or reference member (`Vehicle*`) |
| Aggregation | has-a (shared) | `A ◇── B` | solid, hollow diamond | the **whole** | non-owning pointer member (`vector<Attendant*>`), usually passed in |
| Composition | has-a (owned) | `A ◆── B` | solid, filled diamond | the **whole** | value or `unique_ptr` member (`vector<unique_ptr<ParkingFloor>>`) |
| Inheritance | is-a | `A ──▷ B` | solid, hollow triangle | the **parent** | `class Car : public Vehicle` |
| Realization | can-do | `A ..▷ B` | dashed, hollow triangle | the **interface** | same syntax, but the base has only pure virtual methods |

**Memory trick:** a diamond touches the owner, and a triangle points at the parent.

## All six in one parking lot

```mermaid
classDiagram
    ParkingLot "1" *-- "1..*" ParkingFloor : composition
    ParkingLot "0..1" o-- "0..*" Attendant : aggregation
    ParkingLot ..> Ticket : creates
    Ticket "0..*" --> "1" Vehicle : association
    ExitGate ..> Ticket : uses
    ExitGate ..> PaymentMethod : uses
    Vehicle <|-- Car : inheritance
    PaymentMethod <|.. UpiPayment : realization
    class PaymentMethod {
        <<interface>>
        +pay(amount)
    }
```

## Each one in code

The C++ snippets assume `using namespace std;` and the usual headers (`<memory>`, `<string>`, `<vector>`).

### 1. Dependency (uses-a)

The gate needs a payment method only while `checkout` runs. It doesn't store it.

```cpp
class ExitGate {
public:
    void checkout(const Ticket& ticket, PaymentMethod& payment) {
        payment.pay(ticket.amountDue());
    }
};
```

### 2. Association (knows-a)

The ticket stores a reference to the vehicle, but the vehicle isn't a *part* of the ticket, and neither owns the other. The vehicle must stay alive for as long as the ticket points to it.

```cpp
class Ticket {
    Vehicle* vehicle;   // points to it, doesn't own it

public:
    explicit Ticket(Vehicle* vehicle) : vehicle(vehicle) {}
};
```

Association can go one way (`Ticket --> Vehicle`) or both ways (a plain line, where each class holds a reference to the other). Prefer one way, because two-way links have to be kept in sync.

### 3. Aggregation (has-a, shared)

Attendants belong to the lot's staff, but they exist before it and can move to another lot. They are **passed in**.

```cpp
class ParkingLot {
    vector<Attendant*> attendants;   // not owned

public:
    explicit ParkingLot(vector<Attendant*> attendants)
        : attendants(move(attendants)) {}
};
```

### 4. Composition (has-a, owned)

A floor makes no sense without its lot. The lot **creates** its floors and doesn't share them. `unique_ptr` means one owner, so destroying the lot destroys its floors.

```cpp
class ParkingLot {
    vector<unique_ptr<ParkingFloor>> floors;   // owned

public:
    void addFloor(int number) {
        floors.push_back(make_unique<ParkingFloor>(number));
    }
};
```

### 5. Inheritance (is-a)

A car is a vehicle, so it gets the vehicle's fields and behaviour.

```cpp
class Vehicle {
protected:
    string plate;

public:
    explicit Vehicle(string plate) : plate(move(plate)) {}
    virtual ~Vehicle() = default;
};

class Car : public Vehicle {
public:
    using Vehicle::Vehicle;   // reuse the parent's constructor
};
```

### 6. Realization (can-do)

The interface says *what*, and the class supplies *how*.

```cpp
class PaymentMethod {   // C++ "interface": only pure virtual methods
public:
    virtual ~PaymentMethod() = default;
    virtual void pay(int amount) = 0;
};

class UpiPayment : public PaymentMethod {
public:
    void pay(int amount) override { /* call the UPI provider */ }
};
```

## The confusing trio: association, aggregation, composition

All three are a member variable in the code. The difference is **who owns the object**, and what happens to it when the holder goes away.

| | Association | Aggregation | Composition |
|---|---|---|---|
| Example | Ticket and Vehicle | ParkingLot and Attendant | ParkingLot and ParkingFloor |
| Is it a whole and its part? | No | Yes | Yes |
| Can the part be shared? | Yes | Yes | No, one owner at a time |
| Delete the holder | Vehicle survives | Attendant survives | Floors go too |

In C++ the member type usually shows ownership: a value or `unique_ptr` suggests composition, and a raw pointer or reference suggests association or aggregation. Association and aggregation can look identical, so only the meaning separates them.

"Created inside" vs "passed in" is a **hint**, not the rule. A factory can build a part and hand it over for good (by moving a `unique_ptr` in), and that is still composition.

Aggregation is loosely defined even in UML itself. If you can't decide between association and aggregation, draw association and move on.

## Multiplicity

The numbers at the ends of a line say how many objects take part. Read the number at the **far** end: one `ParkingLot` has `1..*` floors.

| Notation | Meaning |
|---|---|
| `1` | exactly one |
| `0..1` | optional |
| `*` or `0..*` | any number, including none |
| `1..*` | at least one |

## How to choose

1. Is A a **kind of** B? If B is a class, use **inheritance**. If B is an interface, use **realization**.
2. Does A only touch B inside a method, without storing it? → **Dependency**
3. A stores B, but B isn't part of A? → **Association**
4. B is part of A, and can outlive it or be shared? → **Aggregation**
5. B is part of A, and dies with it? → **Composition**

## In Node.js

The relationships exist without `interface` or type declarations. In plain JavaScript:

```js
class ParkingLot {
  #floors = [new ParkingFloor(1)];                      // composition: created and owned
  constructor(attendants) { this.attendants = attendants; } // aggregation: passed in
  park(vehicle) { return new Ticket(vehicle); }         // dependency on Ticket
}
```

Plain JavaScript has no `implements`, so realization is by convention (any object with a `pay` method works). TypeScript adds `interface` and `implements`.

## Self-test

- `Order` and `OrderLine` → **composition** (a line has no meaning without its order).
- `Playlist` and `Song` → **aggregation** (delete the playlist and the songs remain).
- `Doctor` and `Patient` → **association** (they know each other, neither is a part).
- `ReportService::generate(PdfWriter& writer)` → **dependency** (parameter only).
- `EmailNotifier` and an abstract `Notifier` with only pure virtual methods → **realization**.

## Interview one-liner

> Dependency is a temporary use, association is a stored reference, aggregation is a whole with parts that can live on their own, and composition is a whole that owns its parts' lifetime. Inheritance is "is-a", and realization is implementing an interface.
