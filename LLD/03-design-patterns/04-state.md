# State Pattern

## One-line definition

An object **behaves differently depending on its current state**, and each state is its own class.

**Everyday example:** the power button on a phone. If the phone is off, holding it turns the phone on. If the phone is on, the same button locks the screen. Same action, different result.

## The problem

A vending machine has two actions, and each depends on the state:

```cpp
void pressButton() {
    if (state == "NO_COIN") cout << "INSERT COIN FIRST" << endl;
    else if (state == "HAS_COIN") { /* give the item */ }
    else if (state == "SOLD_OUT") cout << "SOLD OUT" << endl;
}
// insertCoin() needs the same if chain, and so does every other action
```

A new state means editing **every** method, and it is easy to miss one.

## The solution

First, draw the states and what moves between them. This is the most useful step in an interview.

```mermaid
stateDiagram-v2
    [*] --> NoCoin
    NoCoin --> HasCoin : insert coin
    HasCoin --> NoCoin : press button, items left
    HasCoin --> SoldOut : press button, last item
```

Then make one class per state:

| Part | Job | Here |
|---|---|---|
| **Context** | holds the current state and passes actions to it | `VendingMachine` |
| **State** | the interface: every possible action | `State` |
| **Concrete states** | what each action does in that state | `NoCoin`, `HasCoin`, `SoldOut` |

```cpp
#include <iostream>
using namespace std;

class VendingMachine;

// State: one method per action
class State {
public:
    virtual ~State() = default;
    virtual void insertCoin(VendingMachine& m) = 0;
    virtual void pressButton(VendingMachine& m) = 0;
};

class NoCoin : public State {
public:
    void insertCoin(VendingMachine& m) override;
    void pressButton(VendingMachine& m) override;
};

class HasCoin : public State {
public:
    void insertCoin(VendingMachine& m) override;
    void pressButton(VendingMachine& m) override;
};

class SoldOut : public State {
public:
    void insertCoin(VendingMachine& m) override;
    void pressButton(VendingMachine& m) override;
};

// Context
class VendingMachine {
public:
    NoCoin noCoin;
    HasCoin hasCoin;
    SoldOut soldOut;
    int items;

    explicit VendingMachine(int items) : items(items) {
        if (items > 0) current = &noCoin;
        else current = &soldOut;
    }

    // the state points into this object, so a copy would be wrong
    VendingMachine(const VendingMachine&) = delete;
    VendingMachine& operator=(const VendingMachine&) = delete;

    void setState(State& s) { current = &s; }

    void insertCoin() { current->insertCoin(*this); }    // no if
    void pressButton() { current->pressButton(*this); }  // no if

private:
    State* current;
};

// What each action does in each state
void NoCoin::insertCoin(VendingMachine& m) {
    cout << "COIN ACCEPTED" << endl;
    m.setState(m.hasCoin);
}
void NoCoin::pressButton(VendingMachine&) { cout << "INSERT COIN FIRST" << endl; }

void HasCoin::insertCoin(VendingMachine&) { cout << "COIN RETURNED" << endl; }
void HasCoin::pressButton(VendingMachine& m) {
    cout << "ITEM GIVEN" << endl;
    m.items--;
    if (m.items > 0) m.setState(m.noCoin);
    else m.setState(m.soldOut);
}

void SoldOut::insertCoin(VendingMachine&) { cout << "COIN RETURNED" << endl; }
void SoldOut::pressButton(VendingMachine&) { cout << "SOLD OUT" << endl; }

int main() {
    VendingMachine machine(1);
    machine.pressButton();
    machine.insertCoin();
    machine.pressButton();
    machine.pressButton();
}
```

Output:

```text
INSERT COIN FIRST
COIN ACCEPTED
ITEM GIVEN
SOLD OUT
```

`pressButton()` was called three times and did three different things, with no `if` on the state.

**Why is `class VendingMachine;` at the top?** The states mention the machine, and the machine contains the states. That line tells the compiler the class exists, and the state methods are written after the full class is known.

## Benefits

- **Each state in one place:** to see what happens when sold out, read `SoldOut`.
- **Nothing forgotten:** a new state must write every action, or it doesn't compile.
- **Clear moves:** each `setState` call matches an arrow in the diagram.

## When to use it, and when not to

**Use it** when there are several states, several actions, and the result depends on both. Common examples are vending machines, ATMs, elevators and order status.

**Don't use it** for two simple states. An `enum` or a `bool` is enough.

## Common mistakes

- **Starting to code before drawing the states.**
- **Checking the state in the context.** That brings the `if` chain back.
- **Deleting the current state while its method is still running.** This can happen if you store the state in a `unique_ptr` and replace it from inside the state. The code above avoids it by keeping all the states in the machine.

## State vs Strategy

| | State | [Strategy](01-strategy.md) |
|---|---|---|
| Who changes the behaviour? | usually the object itself, as things happen | the caller |
| Do the classes know each other? | often, since one state leads to another | no |
| Question it answers | "what can I do **now**?" | "**which way** should I do this?" |

## Self-test

- What does `pressButton()` do in `VendingMachine`? → **passes the call to the current state.**
- Where does the move from `HasCoin` to `SoldOut` happen? → **in `HasCoin::pressButton`.**
- How many methods must a new state write? → **one for every action in `State`.**

## Interview one-liner

> State lets an object change its behaviour when its internal state changes, by giving each state its own class.
