' Sample: tricky but valid VBScript.
' A comment with brackets ( [ { and a quote " that never closes
Rem Another comment style with ( brackets
Option Explicit

Dim fso, counter, names(2), message
Const GREETING = "Hello (world) [x] {y}"
Const QUOTED = "He said ""hi"" (twice)"

counter = 0
names(0) = "a"
names(1) = "b (c)"
names(2) = "d' not a comment"

Class Person
    Private m_name
    Private m_age

    Private Sub Class_Initialize()
        m_name = ""
        m_age = 0
    End Sub

    Public Property Get Name()
        Name = m_name
    End Property

    Public Property Let Name(value)
        m_name = value
    End Property

    Public Property Get Age()
        Age = m_age
    End Property

    Public Property Let Age(value)
        If value < 0 Then
            Err.Raise 5, "Person", "negative age"
        Else
            m_age = value
        End If
    End Property

    Public Function Greet(other)
        Greet = "Hello " & other & ", I am " & m_name & " (" & m_age & ")"
    End Function
End Class

Function Classify(n)
    If n < 0 Then Classify = "negative"
    If n = 0 Then Classify = "zero" : Exit Function
    If n < 10 Then
        Classify = "small"
    ElseIf n < 100 Then
        Classify = "medium"
    Else
        Classify = "large"
    End If
End Function

Sub ShowAll(items)
    Dim item
    For Each item In items
        WScript.Echo "item: " & item
    Next
End Sub

Function Sum(a, b)
    Sum = a + b
End Function

Sub Loops()
    Dim i, total
    total = 0
    For i = 1 To 10 Step 3
        total = total + i
    Next
    i = 0
    Do While i < 3
        i = i + 1
    Loop
    Do
        i = i - 1
    Loop Until i <= 0
    Do Until i >= 2
        i = i + 1
    Loop
    While i < 5
        i = i + 1
    Wend
    WScript.Echo "total = " & total
End Sub

Sub Dispatch(value)
    Select Case value
        Case 1
            WScript.Echo "one"
        Case 2, 3
            WScript.Echo "two or three"
        Case Else
            WScript.Echo "other (" & value & ")"
    End Select
End Sub

Sub Main()
    Dim p
    Set p = New Person
    With p
        .Name = "Ann"
        .Age = 40
    End With
    WScript.Echo p.Greet("Bob")
    WScript.Echo GREETING, QUOTED
    WScript.Echo Classify(5) & " " & Sum(1, 2)

    On Error Resume Next
    Set fso = CreateObject("Scripting.FileSystemObject")
    If Err.Number <> 0 Then
        WScript.Echo "error: " & Err.Description
        Err.Clear
    End If
    On Error GoTo 0

    ShowAll names
    Loops
    Dispatch 3
    Set p = Nothing
End Sub

Main
