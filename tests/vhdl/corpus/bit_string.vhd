entity bit_string is
    port (
        a : out std_logic_vector(7 downto 0);
        b : out std_logic_vector(2 downto 0);
        c : out std_logic_vector(3 downto 0)
    );
end entity bit_string;
architecture rtl of bit_string is
begin
    a <= X"FF";
    b <= O"7";
    c <= B"1010";
end architecture rtl;
