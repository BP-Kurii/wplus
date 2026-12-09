' Sample: tricky but valid VB.NET.
' A comment with brackets ( [ { and a quote " that never closes
Option Strict On
Option Explicit On
Imports System
Imports System.Collections.Generic
Imports System.Linq
Namespace Demo.Samples
#Region "Types"
    Public Enum Color
        Red = 1
        Green
        Blue
    End Enum
    Public Structure Point
        Public X As Integer
        Public Y As Integer
        Public Sub New(x As Integer, y As Integer)
            Me.X = x
            Me.Y = y
        End Sub
    End Structure
    Public Interface IGreeter
        Function Greet(name As String) As String
    End Interface
#End Region
    Public Class Person
        Implements IGreeter
        Private _name As String
        Private ReadOnly _tags As New List(Of String)()
        Public Property Name As String
            Get
                Return _name
            End Get
            Set(value As String)
                _name = value
            End Set
        End Property
        Public Property Age As Integer = 30
        Public Function Greet(name As String) As String Implements IGreeter.Greet
            Return $"Hello {name} ({Me.Name})"
        End Function
        Public Function Quote(text As String) As String
            Return "He said ""hi"" (twice) [ok]: " & text
        End Function
    End Class
    Public Module Program
        Private Function Classify(n As Integer) As String
            If n < 0 Then Return "negative"
            If n = 0 Then n = 1
            If n < 10 Then
                Return "small"
            ElseIf n < 100 Then
                Return "medium"
            Else
                Return "large"
            End If
        End Function
        Private Sub Loops(items As List(Of String))
            Dim total As Integer = 0
            For i As Integer = 0 To 10 Step 2
                total += i
            Next
            For Each item As String In items
                Console.WriteLine(item)
            Next
            Dim k As Integer = 0
            While k < 3
                k += 1
            End While
            Do
                k -= 1
            Loop Until k <= 0
            Do While k < 2
                k += 1
            Loop
        End Sub
        Private Function Compute(a As Integer, b As Integer) As Integer
            Dim result As Integer = a +
                b *
                2
            Dim longCall As Integer = Math.Max(a, _
                                               b)
            Return result + longCall
        End Function
        Private Sub Lambdas()
            Dim doubler = Function(x As Integer) x * 2
            Dim printer = Sub(s As String)
                              Console.WriteLine($"{s} ({s.Length})")
                          End Sub
            Dim nums As Integer() = {1, 2, 3}
            Dim evens = nums.Where(Function(n) n Mod 2 = 0).Select(Function(n) doubler(n)).ToList()
            printer("done")
        End Sub
        Private Sub Resources()
            Using reader As New IO.StringReader("a" & vbCrLf & "b")
                Dim line As String = reader.ReadLine()
                Console.WriteLine(line)
            End Using
            Dim p As New Person()
            With p
                .Name = "Ann"
                .Age = 40
            End With
            Select Case p.Age
                Case 0
                    Console.WriteLine("zero")
                Case 1 To 17
                    Console.WriteLine("minor")
                Case Is >= 65
                    Console.WriteLine("senior")
                Case Else
                    Console.WriteLine("adult")
            End Select
            Try
                Dim x As Integer = Integer.Parse("12")
                Console.WriteLine(x)
            Catch ex As FormatException When ex.Message.Length > 0
                Console.WriteLine("bad format (" & ex.Message & ")")
            Catch ex As Exception
                Throw
            Finally
                Console.WriteLine("finally")
            End Try
        End Sub
        Public Sub Main()
            Dim items As New List(Of String) From {"a", "b"}
            Loops(items)
            Lambdas()
            Resources()
            Console.WriteLine(Classify(Compute(1, 2)))
        End Sub
    End Module
End Namespace
