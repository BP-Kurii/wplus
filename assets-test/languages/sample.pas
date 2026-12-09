unit SampleUnit;
{ A brace comment with ( brackets [ and a quote ' that never closes }
(* A paren comment with ) and { and 'quotes' *)
// A line comment with ( [ { and "quotes"
{$mode objfpc}{$H+}
interface
uses
  SysUtils, Classes;
type
  TFoo = class;
  TColor = (clRed, clGreen, clBlue);
  TColorSet = set of TColor;
  TIntArray = array[0..9] of Integer;
  TPoint = record
    X, Y: Integer;
  end;
  TFoo = class(TObject)
  private
    FName: string;
    FCount: Integer;
    function GetCount: Integer;
    procedure SetCount(AValue: Integer);
  public
    constructor Create(const AName: string);
    destructor Destroy; override;
    procedure Run(Times: Integer); virtual;
    function Describe: string;
    property Name: string read FName write FName;
    property Count: Integer read GetCount write SetCount;
  end;
  TBar = class(TFoo)
  public
    procedure Run(Times: Integer); override;
  end;
function Classify(N: Integer): string;
procedure Swap(var A, B: Integer);
implementation
const
  Quoted = 'it''s (here) [ok] {not a comment}';
  Empty = '';
  Letter = '''';
constructor TFoo.Create(const AName: string);
begin
  inherited Create;
  FName := AName;
  FCount := 0;
end;
destructor TFoo.Destroy;
begin
  FName := '';
  inherited Destroy;
end;
function TFoo.GetCount: Integer;
begin
  Result := FCount;
end;
procedure TFoo.SetCount(AValue: Integer);
begin
  if AValue < 0 then
    raise Exception.Create('negative (' + IntToStr(AValue) + ')')
  else
    FCount := AValue;
end;
procedure TFoo.Run(Times: Integer);
var
  I: Integer;
begin
  for I := 1 to Times do
  begin
    Inc(FCount);
    if FCount mod 2 = 0 then
      Continue;
  end;
end;
function TFoo.Describe: string;
begin
  Result := Format('%s (%d) %s', [FName, FCount, Quoted]);
end;
procedure TBar.Run(Times: Integer);
begin
  inherited Run(Times * 2);
end;
function Classify(N: Integer): string;
begin
  case N of
    0: Result := 'zero';
    1..9: Result := 'small';
    10, 20, 30: Result := 'round';
  else
    Result := 'large';
  end;
end;
procedure Swap(var A, B: Integer);
var
  T: Integer;
begin
  T := A;
  A := B;
  B := T;
end;
procedure Demo;
var
  Foo: TFoo;
  K: Integer;
  Items: TIntArray;
  procedure Fill(Value: Integer);
  var
    J: Integer;
    function Twice(V: Integer): Integer;
    begin
      Result := V * 2;
    end;
  begin
    for J := Low(Items) to High(Items) do
      Items[J] := Twice(Value) + J;
  end;
begin
  Foo := TBar.Create('demo');
  try
    try
      Foo.Run(3);
      Fill(2);
      K := 0;
      repeat
        Inc(K);
      until K >= 3;
      while K > 0 do
      begin
        Dec(K);
        if (K = 1) and not (Items[0] < 0) then
          WriteLn('one (' + Classify(K) + ')');
      end;
      Swap(Items[0], Items[1]);
    except
      on E: Exception do
        WriteLn('error: ', E.Message);
    end;
  finally
    Foo.Free;
  end;
end;
initialization
  Demo;
end.
