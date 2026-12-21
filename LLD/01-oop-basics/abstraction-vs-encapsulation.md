# Abstraction vs Encapsulation

## One-line difference

- **Abstraction** hides **complexity** (how it works), so the user doesn't have to think about it.
- **Encapsulation** hides **data** (what's inside), so nobody can corrupt it.

## The fan and switch example

Take a fan and its switch. To turn the fan on or off, I just flip the switch. I don't need to know how the motor or the wiring inside the fan works. All I need to know is that on means the fan runs and off means it stops. That's **abstraction**: the switch hides the fan's internal complexity and gives me a simple interface.

The live wires are sealed inside the switchboard. I can't apply voltage to them by hand to start the fan. The switch is the only way to change the fan's state, and the regulator only lets me pick valid speeds, say 1 to 5. That's **encapsulation**: the internal state is protected and can only be changed through the exposed controls, which apply their own rules.

So abstraction hides *how it works*, and encapsulation protects *what's inside*.

## Same example in code

```java
// Abstraction: the user only sees WHAT the fan can do
interface Switchable {
    void switchOn();
    void switchOff();
}

// Encapsulation: state is private and changes only through methods that enforce rules
class Fan implements Switchable {
    private boolean isOn;            // the "live wires": hidden
    private int speed = 1;

    public void switchOn()  { isOn = true;  startMotor(); }
    public void switchOff() { isOn = false; stopMotor();  }

    public void setSpeed(int speed) {        // the "regulator"
        if (speed < 1 || speed > 5)
            throw new IllegalArgumentException("Speed must be 1 to 5");
        this.speed = speed;
    }

    private void startMotor() { /* internal details */ }
    private void stopMotor()  { /* internal details */ }
}
```

## Side by side

| | Abstraction | Encapsulation |
|---|---|---|
| Hides | Complexity (how it works) | Data (internal state) |
| Question it answers | What should the outside world see? | How do I stop people messing with the internals? |
| Level | Design level | Implementation level |
| Main tools | Interfaces, abstract classes | `private` fields, getters/setters, validation |
| Fan example | The switch as a simple on/off control | Wires sealed in the switchboard, regulator limits speed |
| Goal | Simplicity | Safety and integrity |

## How they work together

1. **Abstraction** decides what the outside world sees (the switch).
2. **Encapsulation** enforces that boundary by locking everything else away (sealed wires).

## Self-test

- Main benefit is "I don't need to know how this works" → **abstraction**.
- Main benefit is "nobody can corrupt this" → **encapsulation**.

## Interview one-liner

> Abstraction is about hiding complexity: exposing only what an object does, not how. Encapsulation is about hiding data: bundling state with the methods that operate on it and restricting direct access so the object can't be put into an invalid state.
