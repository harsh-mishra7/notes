# Observer Pattern

## One-line definition

When one object changes, **everyone who signed up is told automatically**.

**Everyday example:** you subscribe to a YouTube channel. When a video comes out, every subscriber is notified. The channel doesn't need to know who you are, only that you are on the list.

## The problem

When a car parks, the entrance board must update. Then someone asks for a phone app update too:

```cpp
void park() {
    freeSpots--;
    board.show(freeSpots);
    app.notify(freeSpots);   // a new listener? edit ParkingLot again
}
```

`ParkingLot` should look after parking, but now it has to know about every screen and app.

## The solution

| Part | Job | Here |
|---|---|---|
| **Subject** | keeps a list of observers and tells them about changes | `ParkingLot` |
| **Observer** | the interface: "you can notify me" | `SpotObserver` |
| **Concrete observers** | react in their own way | `DisplayBoard`, `PhoneApp` |

```mermaid
classDiagram
    class SpotObserver {
        <<interface>>
        +update(freeSpots)
    }
    ParkingLot --> "0..*" SpotObserver : notifies
    SpotObserver <|.. DisplayBoard
    SpotObserver <|.. PhoneApp
```

```cpp
#include <algorithm>
#include <iostream>
#include <vector>
using namespace std;

// Observer
class SpotObserver {
public:
    virtual ~SpotObserver() = default;
    virtual void update(int freeSpots) = 0;
};

// Subject
class ParkingLot {
    int freeSpots;
    vector<SpotObserver*> observers;   // not owned

    void notifyAll() {
        for (SpotObserver* o : observers) o->update(freeSpots);
    }

public:
    explicit ParkingLot(int spots) : freeSpots(spots) {}

    void subscribe(SpotObserver* o) { observers.push_back(o); }

    void unsubscribe(SpotObserver* o) {
        observers.erase(remove(observers.begin(), observers.end(), o), observers.end());
    }

    void park() {
        freeSpots--;
        notifyAll();   // doesn't know who is listening
    }
};

// Concrete observers
class DisplayBoard : public SpotObserver {
public:
    void update(int freeSpots) override { cout << "BOARD " << freeSpots << endl; }
};

class PhoneApp : public SpotObserver {
public:
    void update(int freeSpots) override { cout << "APP " << freeSpots << endl; }
};

int main() {
    DisplayBoard board;
    PhoneApp app;
    ParkingLot lot(5);

    lot.subscribe(&board);
    lot.subscribe(&app);
    lot.park();

    lot.unsubscribe(&app);
    lot.park();
}
```

Output:

```text
BOARD 4
APP 4
BOARD 3
```

## You have used this in JavaScript

```js
button.addEventListener("click", handleClick);
```

The button is the subject, `handleClick` is the observer, and `addEventListener` is `subscribe`. Node's `EventEmitter` is the same idea.

## Benefits

- **Loose coupling:** the parking lot only knows the `SpotObserver` interface.
- **Easy to add:** an SMS alert is a new class and one `subscribe` call.
- **Flexible:** observers can join and leave while the program runs.

## When to use it, and when not to

**Use it** when one change matters to several objects, and the list may grow or change.

**Don't use it** when there is one fixed listener. A direct call is easier to follow.

## Common mistakes

- **Destroying an observer without unsubscribing it.** The subject keeps a pointer to a dead object. In JavaScript, a forgotten listener is a common memory leak.
- **Subscribing or unsubscribing inside `update()`.** This changes the list while it is being looped over.
- **Relying on the order** in which observers are called.
- **Slow work in `update()`.** In this version, everyone after it has to wait.

## Observer vs Pub/Sub

In Observer, the subject keeps the list and calls the observers directly. In Pub/Sub, a **broker** such as Kafka sits in the middle, so the two sides don't know about each other. Pub/Sub is common in HLD.

## Self-test

- Who keeps the list of observers? → **the subject.**
- What changes in `ParkingLot` when an SMS alert is added? → **nothing.**
- What must an observer do before it is destroyed? → **unsubscribe.**

## Interview one-liner

> Observer is a one-to-many relationship where a subject notifies all its subscribers of a change, without knowing their concrete types.
