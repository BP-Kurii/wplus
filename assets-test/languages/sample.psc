Scriptname SampleQuestScript extends Quest conditional
{Block comment: describes this script with ( brackets [ and "quotes" }

; A line comment with brackets ( [ { and a quote " that never closes

import Game
import Debug

;/ A block comment style
   spanning lines with Function and EndFunction inside /;

Int Property Counter Auto
Float Property Speed = 1.5 Auto
String Property Greeting = "Hello (world) [x] {y}" Auto
Actor Property PlayerRef Auto Const
Bool Property Enabled Auto Hidden
Form[] Property Items Auto

Int Property Level
    Int Function Get()
        return Counter / 2
    EndFunction
    Function Set(Int value)
        Counter = value * 2
    EndFunction
EndProperty

Int myCounter = 0
String[] names

Event OnInit()
    Debug.Trace("Quest started (init) ; not a comment")
    names = new String[3]
    names[0] = "first"
    names[1] = "second [2]"
    RegisterForSingleUpdate(5.0)
EndEvent

Event OnUpdate()
    If Enabled && Counter < 10
        Counter += 1
    ElseIf Counter >= 10
        Counter = 0
    Else
        Debug.Notification("Idle ; waiting")
    EndIf
    RegisterForSingleUpdate(Speed * 2.0)
EndEvent

Function Reset(Bool force = false)
    If force || Counter > 100
        Counter = 0
        myCounter = 0
    EndIf
EndFunction

Int Function Add(Int a, Int b = 1) global
    return (a + b) * 2
EndFunction

String Function Describe(Actor target)
    If target == None
        return "nobody"
    EndIf
    String name = target.GetDisplayName()
    return name + " (level " + target.GetLevel() as String + ")"
EndFunction

Function Loop()
    Int i = 0
    While i < 3
        Debug.Trace("i = " + i)
        i += 1
    EndWhile

    Int j = 0
    While j < Items.Length
        If Items[j] != None
            Debug.Trace("item " + j)
        EndIf
        j += 1
    EndWhile
EndFunction

Auto State Waiting
    Event OnBeginState()
        Debug.Trace("Entering Waiting")
    EndEvent

    Function Advance()
        GoToState("Running")
    EndFunction
EndState

State Running
    Event OnBeginState()
        Debug.Trace("Entering { Running }")
    EndEvent

    Function Advance()
        GoToState("Waiting")
    EndFunction

    Event OnEndState()
        Counter = Add(Counter, 2)
    EndEvent
EndState

Function Advance()
    ; empty in the default state
EndFunction
